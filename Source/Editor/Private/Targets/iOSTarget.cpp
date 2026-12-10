#include "Targets/iOSTarget.h"

#include "Apple/AppleSigning.h"
#include "BuildIcon.h"
#include "Platform/EditorPlatform.h"
#include "iOS/iOSDevices.h"
#include "iOS/iOSPackaging.h"

#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <cctype>
#include <charconv>
#include <filesystem>
#include <format>
#include <span>
#include <string_view>
#include <system_error>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view DefaultMinimumVersion = "17.0";
		constexpr std::string_view DefaultSigningIdentity = "-";
		constexpr i32 MINIMUM_IOS_MAJOR = 17;

		void AddIssue(Vector<BuildIssue>& out, BuildIssueSeverity severity, const str& profile, const char* key, str message) {
			out.push_back(BuildIssue{severity, profile, str(key), std::move(message)});
		}

		bool IsHost() {
			return EditorPlatform::GetHostPlatformName() == "MacOS";
		}

		str ReadSetting(const ResolvedProfile* profile, std::string_view key, std::string_view fallback) {
			const ResolvedSetting* setting = profile ? profile->Find(key) : nullptr;
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		str ResolveProjectPath(const str& projectRoot, const str& path) {
			if (path.empty() || fs::path(path).is_absolute()) {
				return path;
			}
			return (fs::path(projectRoot) / path).generic_string();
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

		str MissingSDKFix(std::string_view targetSDK) {
			const std::string_view preset = targetSDK == "Simulator" ? "iossimulator-arm64-static-release" : "ios-arm64-static-release";
			return std::format("Run `cmake --preset {0}` -> `cmake --build --preset {0}`.", preset);
		}

		BuildSettingDesc MakeDesc(const char* key, BuildSettingType type, const char* label, const char* help, const char* defaultValue = "") {
			BuildSettingDesc desc;
			desc.key = key;
			desc.type = type;
			desc.merge = BuildMergePolicy::Replace;
			desc.label = label;
			desc.help = help;
			desc.defaultValue = defaultValue;
			return desc;
		}

		void BuildProfileCompanionUpdates(const AppleSigning::ProvisioningProfileInfo& info,
										  const ResolvedProfile& profile,
										  std::span<const AppleSigning::SigningIdentity> identities,
										  Vector<BuildSettingAssignment>& out) {
			if (!info.teamId.empty()) {
				out.push_back({"teamId", info.teamId});
			}
			if (!info.bundleIdPattern.empty() && info.bundleIdPattern.find('*') == str::npos) {
				const str currentBundle = ReadSetting(&profile, "bundleId", "");
				if (currentBundle.empty() || currentBundle != info.bundleIdPattern) {
					out.push_back({"bundleId", info.bundleIdPattern});
				}
			}
			const str currentIdentity = ReadSetting(&profile, "signingIdentity", DefaultSigningIdentity);
			if (currentIdentity.empty() || currentIdentity == DefaultSigningIdentity) {
				AppleSigning::SigningIdentity matched;
				if (AppleSigning::ChooseMatchingIdentity(identities, &info, true, matched)) {
					out.push_back({"signingIdentity", matched.name});
				}
			}
		}

	} // anonymous namespace

	void iOSTarget::RegisterSteps() {
		BuildStepRegistry::Register("ios-package", BuildPhase::Package, &iOSPackaging::RunPackageStep, nullptr, Id);
	}

	str iOSTarget::TripleFor(std::string_view targetSDK) {
		return targetSDK == "Simulator" ? str(SimulatorTriple) : str(DeviceTriple);
	}

	bool iOSTarget::IsValidBundleIdentifier(std::string_view value) {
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

	bool iOSTarget::IsValidMinimumVersion(std::string_view value) {
		if (value.empty()) {
			return false;
		}
		const size_t dot = value.find('.');
		const std::string_view majorPart = dot == std::string_view::npos ? value : value.substr(0, dot);
		i32 major = 0;
		const auto [majorEnd, majorErr] = std::from_chars(majorPart.data(), majorPart.data() + majorPart.size(), major);
		if (majorErr != std::errc{} || majorEnd != majorPart.data() + majorPart.size() || major < MINIMUM_IOS_MAJOR) {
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

	str iOSTarget::ResolveBundleIdentifier(const str& projectPath, const ResolvedProfile& profile) {
		const str chosen = ReadSetting(&profile, "bundleId", "");
		if (!chosen.empty()) {
			return chosen;
		}
		str name;
		u64 created = 0;
		if (!projectPath.empty()) {
			ProjectOps::ReadProjectFile(projectPath, name, created);
			if (name.empty()) {
				name = ScriptProjectOps::GetModuleName(projectPath);
			}
		}
		if (name.empty()) {
			name = ReadSetting(&profile, "executableName", "app");
		}
		return "com.shalltear." + SanitizeBundleSegment(name);
	}

	str iOSTarget::BuildInfoPlist(std::string_view displayName, std::string_view executableName, std::string_view bundleId,
								  std::string_view version, u32 buildNumber, std::string_view minimumVersion,
								  std::string_view orientation, bool hasIcon) {
		return iOSPackaging::BuildInfoPlist(displayName, executableName, bundleId, version, buildNumber, minimumVersion, orientation, hasIcon);
	}

	bool iOSTarget::ExtractEntitlementsFromProfilePlist(std::string_view cmsPlist, str& outEntitlementsPlist) {
		return iOSPackaging::ExtractEntitlementsFromProfilePlist(cmsPlist, outEntitlementsPlist);
	}

	bool iOSTarget::PackageIpa(const str& appBundlePath, const str& ipaOutputPath, str& outError) {
		return iOSPackaging::PackageIpa(appBundlePath, ipaOutputPath, outError);
	}

	bool iOSTarget::IsAvailable(str& outReason) const {
		outReason.clear();
		if (!IsHost()) {
			outReason = "iOS builds need a macOS host";
			return false;
		}
		return true;
	}

	void iOSTarget::DescribeSettings(Vector<BuildSettingDesc>& out) const {
		out.push_back(MakeDesc("bundleId", BuildSettingType::String, "Bundle Identifier",
							   "reverse-DNS CFBundleIdentifier (empty = com.shalltear.<name>)"));

		BuildSettingDesc targetSDK = MakeDesc("targetSDK", BuildSettingType::Enum, "Target SDK",
											  "Device builds arm64 iphoneos; Simulator builds arm64 iphonesimulator", "Device");
		targetSDK.enumValues = {str("Device"), str("Simulator")};
		out.push_back(std::move(targetSDK));

		out.push_back(MakeDesc("minimumOSVersion", BuildSettingType::String, "Minimum iOS Version",
							   "MinimumOSVersion written into Info.plist (17.0 or newer)", "17.0"));

		BuildSettingDesc orientation = MakeDesc("orientation", BuildSettingType::Enum, "Orientation",
												"supported UIInterfaceOrientation values written into Info.plist", "AutoRotation");
		orientation.enumValues = {str("AutoRotation"), str("Portrait"), str("LandscapeLeft"), str("LandscapeRight")};
		out.push_back(std::move(orientation));

		out.push_back(MakeDesc("signingIdentity", BuildSettingType::String, "Signing Identity",
							   "codesign identity ('-' = ad-hoc, or Apple Development / Apple Distribution)", "-"));
		BuildSettingDesc provisioning = MakeDesc("provisioningProfile", BuildSettingType::Path, "Provisioning Profile",
												 ".mobileprovision embedded into Device builds (empty = auto-match or ad-hoc)");
		provisioning.pathExtensions = {str("mobileprovision")};
		out.push_back(std::move(provisioning));
		out.push_back(MakeDesc("teamId", BuildSettingType::String, "Team ID",
							   "Apple Developer Team ID written into exported Xcode projects"));

		BuildSettingDesc packageFormat = MakeDesc("packageFormat", BuildSettingType::Enum, "Package Format",
												  "App writes <Name>.app directly; IPA wraps Payload/<Name>.app into <Name>.ipa", "App");
		packageFormat.enumValues = {str("App"), str("IPA")};
		out.push_back(std::move(packageFormat));

		out.push_back(MakeDesc("exportXcodeProject", BuildSettingType::Bool, "Export Xcode Project",
							   "write a buildable <Name>.xcodeproj beside the packaged app", "false"));
		out.push_back(MakeDesc("copyDebugSymbols", BuildSettingType::Bool, "Copy Debug Symbols",
							   "emit a .dSYM bundle into the intermediate symbols folder", "false"));
		out.push_back(MakeDesc("launchArguments", BuildSettingType::String, "Launch Arguments",
							   "arguments passed by Build And Run to the iOS app"));
		BuildIcon::DescribeSetting(out);
	}

	void iOSTarget::Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		const str targetSDK = ReadSetting(&profile, "targetSDK", "Device");
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, TripleFor(targetSDK));
		if (probe.root.empty()) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "targetSDK",
					 std::format("a Shalltear iOS player links the game statically + no STATIC SDK built for iOS ({}) was found. {}",
								 targetSDK, probe.fix.empty() ? MissingSDKFix(targetSDK) : probe.fix));
		}

		const str bundleId = ReadSetting(&profile, "bundleId", "");
		if (!bundleId.empty() && !IsValidBundleIdentifier(bundleId)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "bundleId",
					 "'" + bundleId + "' is not a valid reverse-DNS bundle identifier (e.g. com.company.game)");
		}

		const str minimumVersion = ReadSetting(&profile, "minimumOSVersion", DefaultMinimumVersion);
		if (!IsValidMinimumVersion(minimumVersion)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "minimumOSVersion",
					 "'" + minimumVersion + "' is not a valid iOS version (expected 17.0 or newer)");
		}

		const str provisioningProfile = ReadSetting(&profile, "provisioningProfile", "");
		std::error_code ec;
		if (!provisioningProfile.empty() && !fs::is_regular_file(fs::path(ResolveProjectPath(projectPath, provisioningProfile)), ec)) {
			AddIssue(out, BuildIssueSeverity::Error, profile.name, "provisioningProfile",
					 std::format("provisioning profile '{}' was not found", provisioningProfile));
		}

		const bool isDevice = targetSDK != "Simulator";
		const bool isRelease = ReadSetting(&profile, "configuration", "Release") == "Release";
		const str signingIdentity = ReadSetting(&profile, "signingIdentity", DefaultSigningIdentity);
		if (isDevice && isRelease) {
			if (bundleId.empty()) {
				AddIssue(out, BuildIssueSeverity::Warning, profile.name, "bundleId",
						 "bundleId is empty (defaulting to com.shalltear.*). Set a real reverse-DNS bundleId before distributing");
			}
			if (signingIdentity.empty() || signingIdentity == DefaultSigningIdentity) {
				AddIssue(out, BuildIssueSeverity::Warning, profile.name, "signingIdentity",
						 "Release iOS Device builds signed ad-hoc cannot install on physical devices. Set signingIdentity");
			}
			if (provisioningProfile.empty()) {
				AddIssue(out, BuildIssueSeverity::Warning, profile.name, "provisioningProfile",
						 "Release iOS Device builds without a provisioningProfile cannot install on physical devices");
			}
		}

		BuildIcon::Validate(projectPath, profile, out);
	}

	void iOSTarget::ConfigurePipeline(BuildContext& context) const {
		const str targetSDK = ReadSetting(context.profile, "targetSDK", "Device");
		const bool isSimulator = targetSDK == "Simulator";
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, TripleFor(targetSDK));
		context.sdkRoot = probe.root;
		if (!probe.root.empty()) {
			context.Log("static SDK: " + probe.root + " (" + probe.source + ")");
		}

		context.entrySource = "PlayerMain.cpp";
		context.windowedSubsystem = true;
		context.useEditorCompiler = false;
		context.executableSuffix.clear();
		context.windowIconSizes.clear();
		context.defines.push_back("SLT_PLAYER");
		context.configureDefinitions.push_back(isSimulator ? "SHALLTEAR_IOS_PLATFORM=SIMULATOR" : "SHALLTEAR_IOS_PLATFORM=OS");
		const str minimumVersion = ReadSetting(context.profile, "minimumOSVersion", DefaultMinimumVersion);
		if (!minimumVersion.empty()) {
			context.configureDefinitions.push_back("SHALLTEAR_IOS_DEPLOYMENT_TARGET=" + minimumVersion);
		}

		// keep Device and Simulator CMake caches apart so switching targetSDK on a profile stays clean
		context.intermediateDir += isSimulator ? "/iphonesimulator" : "/iphoneos";

		const bool isIpa = ReadSetting(context.profile, "packageFormat", "App") == "IPA";
		context.artifactPath = context.stagingDir + "/" + context.executableName + (isIpa ? ".ipa" : ".app");
		context.stagingDir = context.intermediateDir + "/stage";
	}

	str iOSTarget::GetLaunchCommand(const BuildContext& context) const {
		if (!context.profile || !IsHost() || context.artifactPath.empty()) {
			return {};
		}
		const str bundleId = ResolveBundleIdentifier(context.projectRoot, *context.profile);
		const bool isSimulator = ReadSetting(context.profile, "targetSDK", "Device") == "Simulator";
		const str xcrun = QuoteCommandArgument(EditorPlatform::FindSystemTool("xcrun"));
		if (isSimulator) {
			return std::format("{} simctl launch --console-pty booted {}", xcrun, QuoteCommandArgument(bundleId));
		}
		const str chosen = iOSDevices::GetDeviceRunner().GetChosenDevice();
		if (chosen.empty()) {
			return {};
		}
		return std::format("{} devicectl device process launch --console --device {} -- {}", xcrun, QuoteCommandArgument(chosen),
						   QuoteCommandArgument(bundleId));
	}

	const IBuildDeviceRunner* iOSTarget::GetDeviceRunner() const {
		return &iOSDevices::GetDeviceRunner();
	}

	bool iOSTarget::HasSettingChoices(std::string_view key) const {
		return IsHost() && (key == "signingIdentity" || key == "provisioningProfile" || key == "teamId");
	}

	str iOSTarget::GetSettingBrowseFolder(std::string_view key, const str&, const ResolvedProfile&) const {
		if (IsHost() && key == "provisioningProfile") {
			return AppleSigning::GetPrimaryProvisioningProfileFolder();
		}
		return {};
	}

	void iOSTarget::ListSettingChoices(std::string_view key, const str& projectPath, const ResolvedProfile& profile,
									   Vector<BuildSettingChoice>& out) const {
		if (!IsHost()) {
			return;
		}
		if (key == "signingIdentity") {
			BuildSettingChoice adHoc;
			adHoc.value = str(DefaultSigningIdentity);
			adHoc.label = "Ad-hoc (-)";
			out.push_back(std::move(adHoc));

			AppleSigning::ProvisioningProfileInfo currentProfileInfo;
			bool hasCurrentProfile = false;
			const str currentProfile = ReadSetting(&profile, "provisioningProfile", "");
			if (!currentProfile.empty()) {
				hasCurrentProfile = AppleSigning::LoadProvisioningProfileFile(ResolveProjectPath(projectPath, currentProfile), currentProfileInfo);
			}

			Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
			AppleSigning::ListSigningIdentities(identities);
			for (const AppleSigning::SigningIdentity& identity : identities) {
				BuildSettingChoice choice;
				choice.value = identity.name;
				choice.label = identity.name;
				if (hasCurrentProfile) {
					for (const str& thumb : currentProfileInfo.certificateThumbprints) {
						if (thumb == identity.thumbprint) {
							choice.label += " [matches profile]";
							break;
						}
					}
				}
				out.push_back(std::move(choice));
			}
			return;
		}

		if (key == "provisioningProfile") {
			Vector<AppleSigning::ProvisioningProfileInfo> installed{GetMemoryResource(MemTag::Editor)};
			AppleSigning::ListInstalledProvisioningProfiles(installed);
			Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
			AppleSigning::ListSigningIdentities(identities);
			for (const AppleSigning::ProvisioningProfileInfo& info : installed) {
				BuildSettingChoice choice;
				choice.value = info.path;
				choice.label = AppleSigning::FormatProfileLabel(info);
				BuildProfileCompanionUpdates(info, profile, {identities.data(), identities.size()}, choice.companionUpdates);
				out.push_back(std::move(choice));
			}
			return;
		}

		if (key == "teamId") {
			Vector<AppleSigning::ProvisioningProfileInfo> installed{GetMemoryResource(MemTag::Editor)};
			AppleSigning::ListInstalledProvisioningProfiles(installed);
			for (const AppleSigning::ProvisioningProfileInfo& info : installed) {
				if (info.teamId.empty()) {
					continue;
				}
				bool seen = false;
				for (const BuildSettingChoice& existing : out) {
					if (existing.value == info.teamId) {
						seen = true;
						break;
					}
				}
				if (seen) {
					continue;
				}
				BuildSettingChoice choice;
				choice.value = info.teamId;
				choice.label = info.teamName.empty() ? info.teamId : (info.teamId + " — " + info.teamName);
				out.push_back(std::move(choice));
			}
		}
	}

	void iOSTarget::GatherCompanionUpdates(std::string_view key, std::string_view value, const str& projectPath,
										   const ResolvedProfile& profile, Vector<BuildSettingAssignment>& out) const {
		if (!IsHost() || key != "provisioningProfile" || value.empty()) {
			return;
		}
		const str resolved = ResolveProjectPath(projectPath, str(value));
		AppleSigning::ProvisioningProfileInfo info;
		if (!AppleSigning::LoadProvisioningProfileFile(resolved, info)) {
			return;
		}
		Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
		AppleSigning::ListSigningIdentities(identities);
		BuildProfileCompanionUpdates(info, profile, {identities.data(), identities.size()}, out);
	}

} // namespace Shalltear
