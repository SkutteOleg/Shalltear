#include "Targets/MacOSTarget.h"

#include "Apple/AppleSigning.h"
#include "BuildIcon.h"
#include "Platform/EditorPlatform.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/ProjectOps.h"

#include <cctype>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <format>
#include <system_error>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view DefaultMinimumVersion = "14.0";
		constexpr std::string_view DefaultSigningIdentity = "-";
		constexpr i32 MINIMUM_MACOS_MAJOR = 14;

		void AddIssue(Vector<BuildIssue>& out, BuildIssueSeverity severity, const str& profile, const char* key, str message) {
			out.push_back(BuildIssue{severity, profile, str(key), std::move(message)});
		}

		bool IsHost() {
			return EditorPlatform::GetHostPlatformName() == "MacOS";
		}

		str MissingSDK(const BuildProfileOps::StaticSDKProbe& probe) {
			if (!probe.fix.empty()) {
				return probe.fix;
			}
			return "Run `cmake --preset macos-static-release` -> `cmake --build --preset macos-static-release`.";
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
			return setting->value == "true" || setting->value == "1";
		}

		bool ShouldPackageAsAppBundle(const ResolvedProfile* profile, std::string_view targetId) {
			if (targetId != "MacOS") {
				return false;
			}
			if (ReadBool(profile, "singleFile", false)) {
				return false;
			}
			return ReadBool(profile, "packageAsAppBundle", true);
		}

		bool IsValidBundleIdentifier(std::string_view value) {
			if (value.empty() || value.front() == '.' || value.back() == '.') {
				return false;
			}
			bool hasDot = false;
			char previous = 0;
			for (char ch : value) {
				const bool legal = std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '-' || ch == '.';
				if (!legal || (ch == '.' && previous == '.')) {
					return false;
				}
				if (ch == '.') {
					hasDot = true;
				}
				previous = ch;
			}
			return hasDot;
		}

		bool IsValidMinimumVersion(std::string_view value) {
			if (value.empty()) {
				return false;
			}
			const size_t dot = value.find('.');
			const std::string_view majorPart = dot == std::string_view::npos ? value : value.substr(0, dot);
			i32 major = 0;
			const auto [majorEnd, majorErr] = std::from_chars(majorPart.data(), majorPart.data() + majorPart.size(), major);
			if (majorErr != std::errc{} || majorEnd != majorPart.data() + majorPart.size() || major < MINIMUM_MACOS_MAJOR) {
				return false;
			}
			if (dot == std::string_view::npos) {
				return true;
			}
			const std::string_view rest = value.substr(dot + 1);
			if (rest.empty()) {
				return false;
			}
			const size_t secondDot = rest.find('.');
			const std::string_view minorPart = secondDot == std::string_view::npos ? rest : rest.substr(0, secondDot);
			i32 minor = 0;
			const auto [minorEnd, minorErr] = std::from_chars(minorPart.data(), minorPart.data() + minorPart.size(), minor);
			if (minorErr != std::errc{} || minorEnd != minorPart.data() + minorPart.size() || minor < 0) {
				return false;
			}
			if (secondDot == std::string_view::npos) {
				return true;
			}
			const std::string_view patchPart = rest.substr(secondDot + 1);
			if (patchPart.empty()) {
				return false;
			}
			i32 patch = 0;
			const auto [patchEnd, patchErr] = std::from_chars(patchPart.data(), patchPart.data() + patchPart.size(), patch);
			return patchErr == std::errc{} && patchEnd == patchPart.data() + patchPart.size() && patch >= 0;
		}

		str SanitizeBundleSegment(std::string_view name) {
			str result;
			result.reserve(name.size());
			for (char ch : name) {
				if (std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '-') {
					result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
				}
			}
			return result.empty() ? str("app") : result;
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

		str BuildInfoPlist(std::string_view displayName, std::string_view executableName, std::string_view bundleId,
						   std::string_view version, u32 buildNumber, std::string_view minimumVersion, bool hasIcon) {
			const str bundleVersion = buildNumber > 0 ? std::to_string(buildNumber) : str("1");
			const str shortVersion = version.empty() ? str("1.0") : str(version);
			str plist;
			plist += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
			plist += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
			plist += "<plist version=\"1.0\">\n";
			plist += "<dict>\n";
			plist += "\t<key>CFBundleDevelopmentRegion</key>\n\t<string>en</string>\n";
			plist += "\t<key>CFBundleDisplayName</key>\n\t<string>" + EscapeXML(displayName) + "</string>\n";
			plist += "\t<key>CFBundleExecutable</key>\n\t<string>" + EscapeXML(executableName) + "</string>\n";
			if (hasIcon) {
				plist += "\t<key>CFBundleIconFile</key>\n\t<string>AppIcon</string>\n";
			}
			plist += "\t<key>CFBundleIdentifier</key>\n\t<string>" + EscapeXML(bundleId) + "</string>\n";
			plist += "\t<key>CFBundleInfoDictionaryVersion</key>\n\t<string>6.0</string>\n";
			plist += "\t<key>CFBundleName</key>\n\t<string>" + EscapeXML(displayName) + "</string>\n";
			plist += "\t<key>CFBundlePackageType</key>\n\t<string>APPL</string>\n";
			plist += "\t<key>CFBundleShortVersionString</key>\n\t<string>" + EscapeXML(shortVersion) + "</string>\n";
			plist += "\t<key>CFBundleVersion</key>\n\t<string>" + EscapeXML(bundleVersion) + "</string>\n";
			plist += "\t<key>LSMinimumSystemVersion</key>\n\t<string>" + EscapeXML(minimumVersion) + "</string>\n";
			plist += "\t<key>NSHighResolutionCapable</key>\n\t<true/>\n";
			plist += "\t<key>NSPrincipalClass</key>\n\t<string>NSApplication</string>\n";
			plist += "</dict>\n";
			plist += "</plist>\n";
			return plist;
		}

		bool MovePath(const fs::path& source, const fs::path& destination, str& outError) {
			std::error_code ec;
			fs::create_directories(destination.parent_path(), ec);
			ec.clear();
			fs::remove_all(destination, ec);
			ec.clear();
			fs::rename(source, destination, ec);
			if (ec) {
				outError = std::format("couldn't move '{}' to '{}': {}", source.generic_string(), destination.generic_string(), ec.message());
				return false;
			}
			return true;
		}

		void DescribeSymbols(Vector<BuildSettingDesc>& out) {
			BuildSettingDesc symbols;
			symbols.key = "copyDebugSymbols";
			symbols.type = BuildSettingType::Bool;
			symbols.merge = BuildMergePolicy::Replace;
			symbols.label = "Copy Debug Symbols";
			symbols.help = "emit a .dSYM bundle into the intermediate symbols folder. A Debug configuration has symbols either way";
			symbols.defaultValue = "false";
			out.push_back(std::move(symbols));
		}

		void DescribeSingleFile(Vector<BuildSettingDesc>& out) {
			BuildSettingDesc singleFile;
			singleFile.key = "singleFile";
			singleFile.type = BuildSettingType::Bool;
			singleFile.merge = BuildMergePolicy::Replace;
			singleFile.label = "Single-File Executable";
			singleFile.help = "embed scripts and Data/Content.slpak into a single standalone executable (skips .app bundle wrapping)";
			singleFile.defaultValue = "false";
			out.push_back(std::move(singleFile));
		}

		void DescribeSigning(Vector<BuildSettingDesc>& out) {
			BuildSettingDesc signing;
			signing.key = "signingIdentity";
			signing.type = BuildSettingType::String;
			signing.merge = BuildMergePolicy::Replace;
			signing.label = "Signing Identity";
			signing.help = "codesign identity ('-' = ad-hoc, or Developer ID Application: ...)";
			signing.defaultValue = str(DefaultSigningIdentity);
			out.push_back(std::move(signing));
		}

		BuildStepStatus PackageStep(BuildContext& context) {
			if (!context.target) {
				return BuildStepStatus::Succeeded;
			}
			const std::string_view targetId = context.target->GetId();
			if (targetId != "MacOS" && targetId != "MacOSServer") {
				return BuildStepStatus::Succeeded;
			}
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
				return BuildStepStatus::Succeeded;
			}

			const fs::path staging(context.stagingDir);
			const fs::path bareExe = staging / context.executableName;
			const bool singleFile = ReadBool(context.profile, "singleFile", false);
			const bool bundle = ShouldPackageAsAppBundle(context.profile, targetId);
			const str signingIdentity = ReadSetting(context.profile, "signingIdentity", DefaultSigningIdentity);

			std::error_code ec;
			if (!fs::is_regular_file(bareExe, ec)) {
				context.AddIssue(BuildIssueSeverity::Error, "",
								 std::format("expected executable '{}' was not produced", bareExe.generic_string()));
				return BuildStepStatus::Failed;
			}

			if (singleFile) {
				// single-file executables carry an appended pak overlay; ld already applied a valid arm64 ad-hoc signature
				return BuildStepStatus::Succeeded;
			}

			if (!bundle) {
				if (signingIdentity.empty()) {
					return BuildStepStatus::Succeeded;
				}
				const str command = std::format("{} --force --sign {} {}", QuoteCommandArgument(EditorPlatform::FindSystemTool("codesign")),
												QuoteCommandArgument(signingIdentity), QuoteCommandArgument(bareExe.generic_string()));
				if (!context.StartCommand(command, context.stagingDir)) {
					context.AddIssue(BuildIssueSeverity::Error, "signingIdentity", "couldn't start codesign");
					return BuildStepStatus::Failed;
				}
				return BuildStepStatus::Running;
			}

			const fs::path appBundle = staging / (context.executableName + ".app");
			const fs::path contentsDir = appBundle / "Contents";
			const fs::path executableDir = contentsDir / "MacOS";
			const fs::path resourcesDir = contentsDir / "Resources";
			fs::remove_all(appBundle, ec);
			ec.clear();
			fs::create_directories(executableDir, ec);
			fs::create_directories(resourcesDir, ec);
			if (ec) {
				context.AddIssue(BuildIssueSeverity::Error, "",
								 std::format("couldn't create app bundle '{}': {}", appBundle.generic_string(), ec.message()));
				return BuildStepStatus::Failed;
			}

			str moveError;
			if (!MovePath(bareExe, executableDir / context.executableName, moveError)) {
				context.AddIssue(BuildIssueSeverity::Error, "", moveError);
				return BuildStepStatus::Failed;
			}

			// move any staged dynamic libraries (e.g. GameScripts.dylib and native dependencies) beside the main executable
			for (fs::directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code entryEc;
				if (!it->is_regular_file(entryEc) || it->path().extension() != ".dylib") {
					continue;
				}
				if (!MovePath(it->path(), executableDir / it->path().filename(), moveError)) {
					context.AddIssue(BuildIssueSeverity::Error, "", moveError);
					return BuildStepStatus::Failed;
				}
			}

			if (fs::exists(staging / "Data", ec)) {
				if (!MovePath(staging / "Data", resourcesDir / "Data", moveError)) {
					context.AddIssue(BuildIssueSeverity::Error, "", moveError);
					return BuildStepStatus::Failed;
				}
			}
			for (const char* noticeName : {"THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES-DotNet.txt"}) {
				if (fs::is_regular_file(staging / noticeName, ec)) {
					if (!MovePath(staging / noticeName, resourcesDir / noticeName, moveError)) {
						context.AddIssue(BuildIssueSeverity::Error, "", moveError);
						return BuildStepStatus::Failed;
					}
				}
			}

			bool hasIcon = false;
			if (BuildIcon::HasIcon(context)) {
				TextureAsset iconSource;
				if (!BuildIcon::LoadSource(context, 1024, iconSource)) {
					return BuildStepStatus::Failed;
				}
				Vector<u8> icns{GetMemoryResource(MemTag::Editor)};
				if (!BuildIcon::WriteIcns(iconSource, icns)) {
					context.AddIssue(BuildIssueSeverity::Error, "icon", "couldn't encode macOS AppIcon.icns");
					return BuildStepStatus::Failed;
				}
				Buffer icnsBytes(icns.size(), MemTag::Editor);
				std::memcpy(icnsBytes.data, icns.data(), icns.size());
				const fs::path icnsPath = resourcesDir / "AppIcon.icns";
				if (!FileSystem::WriteFile(Path(icnsPath.generic_string()), icnsBytes)) {
					context.AddIssue(BuildIssueSeverity::Error, "icon",
									 std::format("couldn't write '{}'", icnsPath.generic_string()));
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
			str bundleId = ReadSetting(context.profile, "bundleId", "");
			if (bundleId.empty()) {
				bundleId = "com.shalltear." + SanitizeBundleSegment(context.executableName);
			}
			const str minimumVersion = ReadSetting(context.profile, "minimumOSVersion", DefaultMinimumVersion);
			const str plist = BuildInfoPlist(productName, context.executableName, bundleId, context.version, context.buildNumber,
											 minimumVersion, hasIcon);
			const fs::path plistPath = contentsDir / "Info.plist";
			if (!FileSystem::WriteTextFile(Path(plistPath.generic_string()), plist)) {
				context.AddIssue(BuildIssueSeverity::Error, "",
								 std::format("couldn't write '{}'", plistPath.generic_string()));
				return BuildStepStatus::Failed;
			}

			context.Log(std::format("packaged '{}' ({})", appBundle.filename().generic_string(), bundleId));

			if (signingIdentity.empty()) {
				return BuildStepStatus::Succeeded;
			}
			const str command = std::format("{} --force --deep --sign {} {}", QuoteCommandArgument(EditorPlatform::FindSystemTool("codesign")),
											QuoteCommandArgument(signingIdentity), QuoteCommandArgument(appBundle.generic_string()));
			if (!context.StartCommand(command, context.stagingDir)) {
				context.AddIssue(BuildIssueSeverity::Error, "signingIdentity", "couldn't start codesign");
				return BuildStepStatus::Failed;
			}
			return BuildStepStatus::Running;
		}

	} // anonymous namespace

	void MacOSTarget::RegisterSteps() {
		BuildStepRegistry::Register("macos-package", BuildPhase::Package, &PackageStep, nullptr, "MacOS");
		BuildStepRegistry::Register("macos-server-package", BuildPhase::Package, &PackageStep, nullptr, "MacOSServer");
	}

	bool MacOSTarget::IsAvailable(str& outReason) const {
		outReason.clear();
		if (!IsHost()) {
			outReason = "macOS builds need a macOS host";
			return false;
		}
		return true;
	}

	void MacOSTarget::DescribeSettings(Vector<BuildSettingDesc>& out) const {
		BuildSettingDesc bundleId;
		bundleId.key = "bundleId";
		bundleId.type = BuildSettingType::String;
		bundleId.merge = BuildMergePolicy::Replace;
		bundleId.label = "Bundle Identifier";
		bundleId.help = "reverse-DNS CFBundleIdentifier (empty = com.shalltear.<name>)";
		out.push_back(std::move(bundleId));

		BuildSettingDesc minimumVersionSetting;
		minimumVersionSetting.key = "minimumOSVersion";
		minimumVersionSetting.type = BuildSettingType::String;
		minimumVersionSetting.merge = BuildMergePolicy::Replace;
		minimumVersionSetting.label = "Minimum macOS Version";
		minimumVersionSetting.help = "LSMinimumSystemVersion written into Info.plist (14.0 or newer)";
		minimumVersionSetting.defaultValue = str(DefaultMinimumVersion);
		out.push_back(std::move(minimumVersionSetting));

		DescribeSigning(out);

		BuildSettingDesc appBundle;
		appBundle.key = "packageAsAppBundle";
		appBundle.type = BuildSettingType::Bool;
		appBundle.merge = BuildMergePolicy::Replace;
		appBundle.label = "Package As .app Bundle";
		appBundle.help = "wrap the player executable, Data/Content.slpak, and icon into a signed <Name>.app bundle";
		appBundle.defaultValue = "true";
		out.push_back(std::move(appBundle));

		DescribeSymbols(out);
		DescribeSingleFile(out);
		BuildIcon::DescribeSetting(out);
	}

	void MacOSTarget::Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, Triple);
		if (probe.root.empty()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "",
					 "a Shalltear player links the game statically + no STATIC SDK built for macOS was found. " + MissingSDK(probe));
		}
		if (const str bundleId = ReadSetting(&profile, "bundleId", ""); !bundleId.empty() && !IsValidBundleIdentifier(bundleId)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "bundleId",
					 "'" + bundleId + "' is not a valid reverse-DNS bundle identifier (e.g. com.company.game)");
		}
		const str minimumVersion = ReadSetting(&profile, "minimumOSVersion", DefaultMinimumVersion);
		if (!IsValidMinimumVersion(minimumVersion)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "minimumOSVersion",
					 "'" + minimumVersion + "' is not a valid macOS version (expected 14.0 or newer)");
		}
		if (ReadBool(&profile, "singleFile", false) && ReadSetting(&profile, "signingIdentity", DefaultSigningIdentity) != DefaultSigningIdentity) {
			AddIssue(out, BuildIssueSeverity::Warning, profile.name, "signingIdentity",
					 "single-file executables carry a trailing content overlay and cannot be signed with codesign; use packageAsAppBundle for signed distribution");
		}
		BuildIcon::Validate(projectPath, profile, out);
	}

	void MacOSTarget::ConfigurePipeline(BuildContext& context) const {
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, Triple);
		context.sdkRoot = probe.root;
		if (!probe.root.empty()) {
			context.Log("static SDK: " + probe.root + " (" + probe.source + ")");
		}

		context.entrySource = "PlayerMain.cpp";
		context.windowedSubsystem = true;
		context.executableSuffix.clear();

		context.defines.push_back("SLT_PLAYER");
		context.windowIconSizes = {16, 32, 64, 128, 256, 512};
	}

	str MacOSTarget::GetLaunchCommand(const BuildContext& context) const {
		if (context.stagingDir.empty() || context.executableName.empty() || !IsHost()) {
			return {};
		}
		if (ShouldPackageAsAppBundle(context.profile, GetId())) {
			return QuoteCommandArgument(context.stagingDir + "/" + context.executableName + ".app/Contents/MacOS/" + context.executableName);
		}
		return QuoteCommandArgument(context.stagingDir + "/" + context.executableName);
	}

	bool MacOSTarget::HasSettingChoices(std::string_view key) const {
		return IsHost() && key == "signingIdentity";
	}

	void MacOSTarget::ListSettingChoices(std::string_view key, const str&, const ResolvedProfile&,
										 Vector<BuildSettingChoice>& out) const {
		if (!IsHost() || key != "signingIdentity") {
			return;
		}
		BuildSettingChoice adHoc;
		adHoc.value = str(DefaultSigningIdentity);
		adHoc.label = "Ad-hoc (-)";
		out.push_back(std::move(adHoc));

		Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
		AppleSigning::ListSigningIdentities(identities);
		for (const AppleSigning::SigningIdentity& identity : identities) {
			BuildSettingChoice choice;
			choice.value = identity.name;
			choice.label = identity.name;
			out.push_back(std::move(choice));
		}
	}

	void MacOSServerTarget::DescribeSettings(Vector<BuildSettingDesc>& out) const {
		DescribeSigning(out);
		DescribeSymbols(out);
		DescribeSingleFile(out);
	}

	void MacOSServerTarget::Validate(const str&, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, Triple);
		if (probe.root.empty()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "",
					 "a Shalltear server links the game statically + no STATIC SDK built for macOS was found. " + MissingSDK(probe));
		}
		if (ReadBool(&profile, "singleFile", false) && ReadSetting(&profile, "signingIdentity", DefaultSigningIdentity) != DefaultSigningIdentity) {
			AddIssue(out, BuildIssueSeverity::Warning, profile.name, "signingIdentity",
					 "single-file executables carry a trailing content overlay and cannot be signed with codesign");
		}
	}

	void MacOSServerTarget::ConfigurePipeline(BuildContext& context) const {
		MacOSTarget::ConfigurePipeline(context);

		context.entrySource = "ServerMain.cpp";
		context.windowedSubsystem = false;
		context.windowIconSizes.clear();
		for (str& define : context.defines) {
			if (define == "SLT_PLAYER") {
				define = "SLT_SERVER";
			}
		}

		const ResolvedSetting* setting = context.profile ? context.profile->Find("executableName") : nullptr;
		if (!setting || setting->value.empty()) {
			context.executableName += "Server";
		}
	}

	str MacOSServerTarget::GetLaunchCommand(const BuildContext& context) const {
		if (context.stagingDir.empty() || context.executableName.empty() || !IsHost()) {
			return {};
		}
		return QuoteCommandArgument(context.stagingDir + "/" + context.executableName);
	}

} // namespace Shalltear
