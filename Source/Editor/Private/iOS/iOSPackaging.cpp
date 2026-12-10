#include "iOS/iOSPackaging.h"

#include "Apple/AppleSigning.h"
#include "BuildIcon.h"
#include "Platform/EditorPlatform.h"
#include "Targets/iOSTarget.h"
#include "ZipWriter.h"
#include "iOS/iOSXcodeProject.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/ProjectOps.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>

namespace Shalltear::iOSPackaging {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view DefaultMinimumVersion = "17.0";
		constexpr std::string_view DefaultSigningIdentity = "-";
		constexpr u32 SECURITY_TIMEOUT_SECONDS = 15;
		constexpr u32 UNIX_MODE_EXECUTABLE = 0100755u;
		constexpr u32 UNIX_MODE_REGULAR = 0100644u;

		struct IconSpec {
			const char* filename;
			const char* idiom;
			const char* sizeLabel;
			const char* scaleLabel;
			u32 pixels;
		};

		constexpr IconSpec IconSpecs[] = {
			{"AppIcon60x60@2x.png", "iphone", "60x60", "2x", 120},
			{"AppIcon60x60@3x.png", "iphone", "60x60", "3x", 180},
			{"AppIcon76x76@2x.png", "ipad", "76x76", "2x", 152},
			{"AppIcon83.5x83.5@2x.png", "ipad", "83.5x83.5", "2x", 167},
			{"AppIcon1024x1024.png", "ios-marketing", "1024x1024", "1x", 1024},
		};

		bool IsHost() {
			return EditorPlatform::GetHostPlatformName() == "MacOS";
		}

		str ReadSetting(const ResolvedProfile* profile, std::string_view key, std::string_view fallback) {
			const ResolvedSetting* setting = profile ? profile->Find(key) : nullptr;
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		bool ReadBool(const ResolvedProfile* profile, std::string_view key, bool fallback) {
			const ResolvedSetting* setting = profile ? profile->Find(key) : nullptr;
			if (!setting || setting->value.empty()) {
				return fallback;
			}
			const str lowered = StringUtil::ToLower(setting->value);
			return lowered == "true" || lowered == "1" || lowered == "yes" || lowered == "on";
		}

		str ResolveProjectPath(const str& projectRoot, const str& path) {
			if (path.empty() || fs::path(path).is_absolute()) {
				return path;
			}
			return (fs::path(projectRoot) / path).generic_string();
		}

		str EscapeXML(std::string_view text) {
			str out;
			out.reserve(text.size());
			for (char ch : text) {
				switch (ch) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				case '\'':
					out += "&apos;";
					break;
				default:
					out.push_back(ch);
					break;
				}
			}
			return out;
		}

		bool CopyPathRecursive(const fs::path& source, const fs::path& destination, str& outError) {
			std::error_code ec;
			fs::remove_all(destination, ec);
			ec.clear();
			fs::create_directories(destination.parent_path(), ec);
			ec.clear();
			fs::copy(source, destination, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
			if (ec) {
				outError = std::format("couldn't copy '{}' to '{}': {}", source.generic_string(), destination.generic_string(), ec.message());
				return false;
			}
			return true;
		}

		bool WriteBytesFile(const fs::path& filePath, std::span<const u8> bytes, str& outError) {
			std::error_code ec;
			fs::create_directories(filePath.parent_path(), ec);
			Buffer buffer(bytes.size(), MemTag::Editor);
			if (!bytes.empty()) {
				std::memcpy(buffer.data, bytes.data(), bytes.size());
			}
			if (!FileSystem::WriteFile(Path(filePath.generic_string()), buffer)) {
				outError = std::format("couldn't write '{}'", filePath.generic_string());
				return false;
			}
			return true;
		}

		bool RunSecurityCmsDecode(const str& profilePath, str& outDecodedPlist, str& outError) {
			outDecodedPlist.clear();
			outError.clear();
			ChildProcess process;
			const str command = QuoteCommandArgument(EditorPlatform::FindSystemTool("security")) + " cms -D -i " + QuoteCommandArgument(profilePath);
			if (!process.Start(command, fs::path(profilePath).parent_path().generic_string())) {
				outError = "couldn't start 'security cms' to decode provisioning profile";
				return false;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			i32 exitCode = -1;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(SECURITY_TIMEOUT_SECONDS);
			bool finished = false;
			while (!(finished = process.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
				process.DrainLines(lines);
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			if (!finished) {
				process.Kill();
				outError = "security cms timed out while decoding provisioning profile";
				return false;
			}
			process.DrainLines(lines);
			for (const str& line : lines) {
				outDecodedPlist += line + "\n";
			}
			if (exitCode != 0) {
				outError = std::format("security cms failed (exit code {}): {}", exitCode, StringUtil::Trim(outDecodedPlist));
				return false;
			}
			return true;
		}

		bool GenerateIcons(BuildContext& context, const fs::path& appBundleDir, const fs::path* assetCatalogDir) {
			TextureAsset source;
			if (!BuildIcon::LoadSource(context, 1024, source)) {
				return false;
			}
			str error;
			str contentsJSON;
			if (assetCatalogDir) {
				contentsJSON = "{\n\t\"images\": [\n";
			}
			for (size_t i = 0; i < std::size(IconSpecs); ++i) {
				const IconSpec& spec = IconSpecs[i];
				Vector<u8> rgba{GetMemoryResource(MemTag::Editor)};
				BuildIcon::Fit(source, spec.pixels, spec.pixels, rgba);
				Vector<u8> png{GetMemoryResource(MemTag::Editor)};
				if (!ImageEncoding::EncodePNG(rgba, Vec2I(static_cast<i32>(spec.pixels), static_cast<i32>(spec.pixels)), png)) {
					context.AddIssue(BuildIssueSeverity::Error, "icon", std::format("couldn't encode iOS icon '{}'", spec.filename));
					return false;
				}
				if (!WriteBytesFile(appBundleDir / spec.filename, png, error)) {
					context.AddIssue(BuildIssueSeverity::Error, "icon", error);
					return false;
				}
				if (assetCatalogDir) {
					const fs::path iconSetDir = *assetCatalogDir / "AppIcon.appiconset";
					if (!WriteBytesFile(iconSetDir / spec.filename, png, error)) {
						context.AddIssue(BuildIssueSeverity::Error, "icon", error);
						return false;
					}
					contentsJSON += std::format(
						"\t\t{{ \"filename\": \"{}\", \"idiom\": \"{}\", \"scale\": \"{}\", \"size\": \"{}\" }}{}\n",
						spec.filename, spec.idiom, spec.scaleLabel, spec.sizeLabel, i + 1 < std::size(IconSpecs) ? "," : "");
				}
			}
			if (assetCatalogDir) {
				contentsJSON += "\t],\n\t\"info\": { \"author\": \"xcode\", \"version\": 1 }\n}\n";
				const str rootJSON = "{\n\t\"info\": { \"author\": \"xcode\", \"version\": 1 }\n}\n";
				if (!FileSystem::WriteTextFile(Path((*assetCatalogDir / "Contents.json").generic_string()), rootJSON) ||
					!FileSystem::WriteTextFile(Path((*assetCatalogDir / "AppIcon.appiconset" / "Contents.json").generic_string()), contentsJSON)) {
					context.AddIssue(BuildIssueSeverity::Error, "icon", "couldn't write Assets.xcassets metadata");
					return false;
				}
			}
			return true;
		}

		fs::path ResolveAppBundlePath(const BuildContext& context, bool isIpa) {
			if (isIpa) {
				return fs::path(context.intermediateDir) / "package" / (context.executableName + ".app");
			}
			return fs::path(context.artifactPath);
		}

	} // anonymous namespace

	str BuildInfoPlist(std::string_view displayName, std::string_view executableName, std::string_view bundleId,
					   std::string_view version, u32 buildNumber, std::string_view minimumVersion,
					   std::string_view orientation, bool hasIcon) {
		const str bundleVersion = buildNumber > 0 ? std::to_string(buildNumber) : str("1");
		const str shortVersion = version.empty() ? str("1.0") : str(version);
		const str minVer = minimumVersion.empty() ? str(DefaultMinimumVersion) : str(minimumVersion);

		str plist;
		plist += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
		plist += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
		plist += "<plist version=\"1.0\">\n";
		plist += "<dict>\n";
		plist += "\t<key>CFBundleDevelopmentRegion</key>\n\t<string>en</string>\n";
		plist += "\t<key>CFBundleDisplayName</key>\n\t<string>" + EscapeXML(displayName) + "</string>\n";
		plist += "\t<key>CFBundleExecutable</key>\n\t<string>" + EscapeXML(executableName) + "</string>\n";
		if (hasIcon) {
			plist += "\t<key>CFBundleIcons</key>\n\t<dict>\n\t\t<key>CFBundlePrimaryIcon</key>\n\t\t<dict>\n";
			plist += "\t\t\t<key>CFBundleIconFiles</key>\n\t\t\t<array>\n";
			plist += "\t\t\t\t<string>AppIcon60x60</string>\n";
			plist += "\t\t\t\t<string>AppIcon76x76</string>\n";
			plist += "\t\t\t\t<string>AppIcon83.5x83.5</string>\n";
			plist += "\t\t\t</array>\n";
			plist += "\t\t\t<key>CFBundleIconName</key>\n\t\t\t<string>AppIcon</string>\n";
			plist += "\t\t</dict>\n\t</dict>\n";
		}
		plist += "\t<key>CFBundleIdentifier</key>\n\t<string>" + EscapeXML(bundleId) + "</string>\n";
		plist += "\t<key>CFBundleInfoDictionaryVersion</key>\n\t<string>6.0</string>\n";
		plist += "\t<key>CFBundleName</key>\n\t<string>" + EscapeXML(displayName) + "</string>\n";
		plist += "\t<key>CFBundlePackageType</key>\n\t<string>APPL</string>\n";
		plist += "\t<key>CFBundleShortVersionString</key>\n\t<string>" + EscapeXML(shortVersion) + "</string>\n";
		plist += "\t<key>CFBundleVersion</key>\n\t<string>" + EscapeXML(bundleVersion) + "</string>\n";
		plist += "\t<key>LSRequiresIPhoneOS</key>\n\t<true/>\n";
		plist += "\t<key>MinimumOSVersion</key>\n\t<string>" + EscapeXML(minVer) + "</string>\n";
		plist += "\t<key>UIApplicationSupportsIndirectInputEvents</key>\n\t<true/>\n";
		plist += "\t<key>UIDeviceFamily</key>\n\t<array>\n\t\t<integer>1</integer>\n\t\t<integer>2</integer>\n\t</array>\n";
		plist += "\t<key>UILaunchScreen</key>\n\t<dict/>\n";
		plist += "\t<key>UIRequiredDeviceCapabilities</key>\n\t<array>\n\t\t<string>arm64</string>\n\t\t<string>metal</string>\n\t</array>\n";
		plist += "\t<key>UIStatusBarHidden</key>\n\t<true/>\n";
		plist += "\t<key>UISupportedInterfaceOrientations</key>\n\t<array>\n";
		if (orientation == "Portrait") {
			plist += "\t\t<string>UIInterfaceOrientationPortrait</string>\n";
		} else if (orientation == "LandscapeLeft") {
			// ScreenOrientation::LandscapeLeft (top edge left) maps to UIKit LandscapeRight (matches iOSApplication.mm)
			plist += "\t\t<string>UIInterfaceOrientationLandscapeRight</string>\n";
		} else if (orientation == "LandscapeRight") {
			plist += "\t\t<string>UIInterfaceOrientationLandscapeLeft</string>\n";
		} else {
			plist += "\t\t<string>UIInterfaceOrientationPortrait</string>\n";
			plist += "\t\t<string>UIInterfaceOrientationLandscapeLeft</string>\n";
			plist += "\t\t<string>UIInterfaceOrientationLandscapeRight</string>\n";
			plist += "\t\t<string>UIInterfaceOrientationPortraitUpsideDown</string>\n";
		}
		plist += "\t</array>\n";
		plist += "\t<key>UIViewControllerBasedStatusBarAppearance</key>\n\t<false/>\n";
		plist += "</dict>\n";
		plist += "</plist>\n";
		return plist;
	}

	bool ExtractEntitlementsFromProfilePlist(std::string_view cmsPlist, str& outEntitlementsPlist) {
		outEntitlementsPlist.clear();
		constexpr std::string_view KEY_MARKER = "<key>Entitlements</key>";
		const size_t keyPos = cmsPlist.find(KEY_MARKER);
		if (keyPos == std::string_view::npos) {
			return false;
		}
		const size_t dictStart = cmsPlist.find("<dict>", keyPos + KEY_MARKER.size());
		if (dictStart == std::string_view::npos) {
			return false;
		}
		i32 depth = 0;
		size_t cursor = dictStart;
		size_t dictEnd = std::string_view::npos;
		while (cursor < cmsPlist.size()) {
			const size_t openTag = cmsPlist.find("<dict>", cursor);
			const size_t closeTag = cmsPlist.find("</dict>", cursor);
			if (closeTag == std::string_view::npos) {
				return false;
			}
			if (openTag != std::string_view::npos && openTag < closeTag) {
				++depth;
				cursor = openTag + 6;
			} else {
				--depth;
				cursor = closeTag + 7;
				if (depth == 0) {
					dictEnd = cursor;
					break;
				}
			}
		}
		if (dictEnd == std::string_view::npos) {
			return false;
		}
		outEntitlementsPlist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
							   "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
							   "<plist version=\"1.0\">\n";
		outEntitlementsPlist.append(cmsPlist.substr(dictStart, dictEnd - dictStart));
		outEntitlementsPlist += "\n</plist>\n";
		return true;
	}

	bool PackageIpa(const str& appBundlePath, const str& ipaOutputPath, str& outError) {
		outError.clear();
		std::error_code ec;
		fs::path appPath = fs::path(appBundlePath).lexically_normal();
		while (appPath.filename().empty() && appPath.has_parent_path()) {
			const fs::path parent = appPath.parent_path();
			if (parent == appPath) {
				break;
			}
			appPath = parent;
		}
		if (!fs::is_directory(appPath, ec)) {
			outError = std::format("'{}' is not an app bundle directory", appBundlePath);
			return false;
		}
		const str appName = appPath.filename().generic_string();
		const str exeName = appPath.stem().generic_string();
		if (appName.empty() || exeName.empty()) {
			outError = std::format("'{}' has no valid app bundle name", appBundlePath);
			return false;
		}

		Vector<fs::path> files{GetMemoryResource(MemTag::Editor)};
		for (fs::recursive_directory_iterator it(appPath, ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code entryEc;
			if (it->is_regular_file(entryEc) && !entryEc) {
				files.push_back(it->path());
			}
		}
		if (ec) {
			outError = std::format("couldn't enumerate '{}': {}", appBundlePath, ec.message());
			return false;
		}
		std::sort(files.begin(), files.end());

		ZipWriter writer;
		for (const fs::path& file : files) {
			const str relative = file.lexically_relative(appPath).generic_string();
			const str zipEntry = "Payload/" + appName + "/" + relative;
			const bool isExecutable = relative == exeName;
			writer.AddFile(zipEntry, file.generic_string(), 1, isExecutable ? UNIX_MODE_EXECUTABLE : UNIX_MODE_REGULAR);
		}
		return writer.Finish(ipaOutputPath, outError);
	}

	BuildStepStatus RunPackageStep(BuildContext& context) {
		if (!context.target || context.target->GetId() != iOSTarget::Id) {
			return BuildStepStatus::Succeeded;
		}

		const bool isIpa = ReadSetting(context.profile, "packageFormat", "App") == "IPA";
		const fs::path appBundle = ResolveAppBundlePath(context, isIpa);

		if (context.HasCommand()) {
			i32 exitCode = 0;
			if (!context.TryFinishCommand(exitCode)) {
				return BuildStepStatus::Running;
			}
			if (exitCode != 0) {
				context.AddIssue(BuildIssueSeverity::Error, "signingIdentity",
								 std::format("codesign exited with code {}", exitCode));
				return BuildStepStatus::Failed;
			}
			if (isIpa) {
				str ipaError;
				if (!PackageIpa(appBundle.generic_string(), context.artifactPath, ipaError)) {
					context.AddIssue(BuildIssueSeverity::Error, "packageFormat", ipaError);
					return BuildStepStatus::Failed;
				}
				context.Log(std::format("packaged '{}'", fs::path(context.artifactPath).filename().generic_string()));
			}
			return BuildStepStatus::Succeeded;
		}

		const fs::path staging(context.stagingDir);
		const fs::path bareExe = staging / context.executableName;
		std::error_code ec;
		if (!fs::is_regular_file(bareExe, ec)) {
			context.AddIssue(BuildIssueSeverity::Error, "",
							 std::format("expected iOS executable '{}' was not produced", bareExe.generic_string()));
			return BuildStepStatus::Failed;
		}

		fs::remove_all(appBundle, ec);
		ec.clear();
		fs::create_directories(appBundle, ec);
		if (ec) {
			context.AddIssue(BuildIssueSeverity::Error, "",
							 std::format("couldn't create iOS app bundle '{}': {}", appBundle.generic_string(), ec.message()));
			return BuildStepStatus::Failed;
		}

		str copyError;
		const fs::path bundleExe = appBundle / context.executableName;
		if (!CopyPathRecursive(bareExe, bundleExe, copyError)) {
			context.AddIssue(BuildIssueSeverity::Error, "", copyError);
			return BuildStepStatus::Failed;
		}
		fs::permissions(bundleExe, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
						fs::perm_options::add, ec);
		ec.clear();

		if (fs::exists(staging / "Data", ec)) {
			if (!CopyPathRecursive(staging / "Data", appBundle / "Data", copyError)) {
				context.AddIssue(BuildIssueSeverity::Error, "", copyError);
				return BuildStepStatus::Failed;
			}
		}
		for (const char* noticeName : {"THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES-DotNet.txt"}) {
			if (fs::is_regular_file(staging / noticeName, ec)) {
				if (!CopyPathRecursive(staging / noticeName, appBundle / noticeName, copyError)) {
					context.AddIssue(BuildIssueSeverity::Error, "", copyError);
					return BuildStepStatus::Failed;
				}
			}
		}

		const bool exportXcode = ReadBool(context.profile, "exportXcodeProject", false);
		const fs::path outputDir = fs::path(context.artifactPath).parent_path();
		const fs::path xcodeSupportDir = outputDir / "XcodeSupport";
		const fs::path xcodeAssetsDir = xcodeSupportDir / "Assets.xcassets";

		bool hasIcon = false;
		if (BuildIcon::HasIcon(context)) {
			if (!GenerateIcons(context, appBundle, exportXcode ? &xcodeAssetsDir : nullptr)) {
				return BuildStepStatus::Failed;
			}
			hasIcon = true;
		}

		str productName;
		u64 created = 0;
		ProjectOps::ReadProjectFile(context.projectRoot, productName, created);
		if (productName.empty()) {
			productName = context.executableName;
		}
		const str bundleId = iOSTarget::ResolveBundleIdentifier(context.projectRoot, *context.profile);
		const str minimumVersion = ReadSetting(context.profile, "minimumOSVersion", DefaultMinimumVersion);
		const str orientation = ReadSetting(context.profile, "orientation", "AutoRotation");
		const str plist = BuildInfoPlist(productName, context.executableName, bundleId, context.version,
										 context.buildNumber, minimumVersion, orientation, hasIcon);
		const fs::path plistPath = appBundle / "Info.plist";
		if (!FileSystem::WriteTextFile(Path(plistPath.generic_string()), plist)) {
			context.AddIssue(BuildIssueSeverity::Error, "",
							 std::format("couldn't write '{}'", plistPath.generic_string()));
			return BuildStepStatus::Failed;
		}

		const bool isSimulator = ReadSetting(context.profile, "targetSDK", "Device") == "Simulator";
		str teamId = ReadSetting(context.profile, "teamId", "");
		str signingIdentity = ReadSetting(context.profile, "signingIdentity", DefaultSigningIdentity);
		const str profileSetting = ReadSetting(context.profile, "provisioningProfile", "");
		str resolvedProfile = profileSetting.empty() ? str{} : ResolveProjectPath(context.projectRoot, profileSetting);
		AppleSigning::ProvisioningProfileInfo activeProfile;
		bool hasActiveProfileInfo = false;
		if (!isSimulator && IsHost()) {
			if (resolvedProfile.empty()) {
				Vector<AppleSigning::ProvisioningProfileInfo> installed{GetMemoryResource(MemTag::Editor)};
				AppleSigning::ListInstalledProvisioningProfiles(installed);
				if (AppleSigning::ChooseMatchingProfile({installed.data(), installed.size()}, bundleId, teamId, activeProfile)) {
					resolvedProfile = activeProfile.path;
					hasActiveProfileInfo = true;
					context.Log(std::format("auto-matched provisioning profile '{}' ({}, team {})",
											activeProfile.name, activeProfile.bundleIdPattern, activeProfile.teamId));
				}
			} else {
				hasActiveProfileInfo = AppleSigning::LoadProvisioningProfileFile(resolvedProfile, activeProfile);
			}
			if (hasActiveProfileInfo && teamId.empty() && !activeProfile.teamId.empty()) {
				teamId = activeProfile.teamId;
			}
			if ((signingIdentity.empty() || signingIdentity == DefaultSigningIdentity) && hasActiveProfileInfo) {
				Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
				AppleSigning::ListSigningIdentities(identities);
				AppleSigning::SigningIdentity matchedIdentity;
				if (AppleSigning::ChooseMatchingIdentity({identities.data(), identities.size()}, &activeProfile, !isIpa, matchedIdentity)) {
					signingIdentity = matchedIdentity.name;
					context.Log(std::format("auto-matched signing identity '{}'", signingIdentity));
				}
			}
		}

		if (exportXcode) {
			fs::create_directories(xcodeSupportDir, ec);
			ec.clear();
			const fs::path xcodePlist = xcodeSupportDir / "Info.plist";
			if (!FileSystem::WriteTextFile(Path(xcodePlist.generic_string()), plist)) {
				context.AddIssue(BuildIssueSeverity::Error, "exportXcodeProject",
								 std::format("couldn't write '{}'", xcodePlist.generic_string()));
				return BuildStepStatus::Failed;
			}
			iOSXcodeProject::ExportOptions xcode;
			xcode.projectName = context.executableName;
			xcode.executableName = context.executableName;
			xcode.bundleId = bundleId;
			xcode.version = context.version;
			xcode.buildNumber = context.buildNumber > 0 ? context.buildNumber : 1;
			xcode.minimumVersion = minimumVersion;
			xcode.teamId = teamId;
			xcode.signingIdentity = signingIdentity;
			xcode.isSimulator = isSimulator;
			xcode.outputDirectory = outputDir.generic_string();
			xcode.infoPlistPath = xcodePlist.generic_string();
			if (hasIcon) {
				xcode.appIconCatalogPath = xcodeAssetsDir.generic_string();
			}
			if (fs::exists(staging / "Data", ec)) {
				const fs::path xcodeData = xcodeSupportDir / "Data";
				if (!CopyPathRecursive(staging / "Data", xcodeData, copyError)) {
					context.AddIssue(BuildIssueSeverity::Error, "exportXcodeProject", copyError);
					return BuildStepStatus::Failed;
				}
				xcode.resourcePaths.push_back(xcodeData.generic_string());
			}
			for (const char* noticeName : {"THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES-DotNet.txt"}) {
				if (fs::is_regular_file(staging / noticeName, ec)) {
					const fs::path xcodeNotice = xcodeSupportDir / noticeName;
					if (!CopyPathRecursive(staging / noticeName, xcodeNotice, copyError)) {
						context.AddIssue(BuildIssueSeverity::Error, "exportXcodeProject", copyError);
						return BuildStepStatus::Failed;
					}
					xcode.resourcePaths.push_back(xcodeNotice.generic_string());
				}
			}
			const fs::path ninjaFile = fs::path(context.intermediateDir) / "build.ninja";
			if (fs::is_regular_file(ninjaFile, ec)) {
				iOSXcodeProject::ParseNinjaLinkManifest(ninjaFile.generic_string(), context.intermediateDir,
														context.executableName, xcode.link);
			}
			str xcodeProjectPath;
			str xcodeError;
			if (!iOSXcodeProject::ExportXcodeProject(xcode, xcodeProjectPath, xcodeError)) {
				context.AddIssue(BuildIssueSeverity::Error, "exportXcodeProject", xcodeError);
				return BuildStepStatus::Failed;
			}
			context.Log(std::format("exported Xcode project '{}'", xcodeProjectPath));
		}

		str entitlementsPath;
		if (!isSimulator && !resolvedProfile.empty()) {
			if (!CopyPathRecursive(fs::path(resolvedProfile), appBundle / "embedded.mobileprovision", copyError)) {
				context.AddIssue(BuildIssueSeverity::Error, "provisioningProfile", copyError);
				return BuildStepStatus::Failed;
			}
			str decodedPlist;
			str decodeError;
			if (!RunSecurityCmsDecode(resolvedProfile, decodedPlist, decodeError)) {
				context.AddIssue(BuildIssueSeverity::Error, "provisioningProfile", decodeError);
				return BuildStepStatus::Failed;
			}
			str entitlementsPlist;
			if (!ExtractEntitlementsFromProfilePlist(decodedPlist, entitlementsPlist)) {
				context.AddIssue(BuildIssueSeverity::Error, "provisioningProfile",
								 "provisioning profile has no <Entitlements> dictionary");
				return BuildStepStatus::Failed;
			}
			entitlementsPath = (fs::path(context.intermediateDir) / "entitlements.plist").generic_string();
			if (!FileSystem::WriteTextFile(Path(entitlementsPath), entitlementsPlist)) {
				context.AddIssue(BuildIssueSeverity::Error, "provisioningProfile",
								 std::format("couldn't write '{}'", entitlementsPath));
				return BuildStepStatus::Failed;
			}
		}

		context.Log(std::format("assembled '{}' ({})", appBundle.filename().generic_string(), bundleId));

		if (signingIdentity.empty()) {
			if (isIpa) {
				str ipaError;
				if (!PackageIpa(appBundle.generic_string(), context.artifactPath, ipaError)) {
					context.AddIssue(BuildIssueSeverity::Error, "packageFormat", ipaError);
					return BuildStepStatus::Failed;
				}
				context.Log(std::format("packaged '{}'", fs::path(context.artifactPath).filename().generic_string()));
			}
			return BuildStepStatus::Succeeded;
		}

		str command = std::format("{} --force --sign {}", QuoteCommandArgument(EditorPlatform::FindSystemTool("codesign")),
								  QuoteCommandArgument(signingIdentity));
		if (!entitlementsPath.empty()) {
			command += " --entitlements " + QuoteCommandArgument(entitlementsPath);
		}
		command += " " + QuoteCommandArgument(appBundle.generic_string());
		if (!context.StartCommand(command, outputDir.generic_string())) {
			context.AddIssue(BuildIssueSeverity::Error, "signingIdentity", "couldn't start codesign");
			return BuildStepStatus::Failed;
		}
		return BuildStepStatus::Running;
	}

} // namespace Shalltear::iOSPackaging
