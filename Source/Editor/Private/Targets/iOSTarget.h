#pragma once

#include "Shalltear/Editor/BuildTarget.h"

#include <string_view>

namespace Shalltear {

	class SHALLTEAR_EDITOR_API iOSTarget : public IBuildTarget {
	public:
		static constexpr std::string_view Id = "iOS";
		static constexpr std::string_view DeviceTriple = "arm64-apple-ios17.0";
		static constexpr std::string_view SimulatorTriple = "arm64-apple-ios17.0-simulator";

		static void RegisterSteps();

		static str TripleFor(std::string_view targetSDK);
		static bool IsValidBundleIdentifier(std::string_view value);
		static bool IsValidMinimumVersion(std::string_view value);
		static str ResolveBundleIdentifier(const str& projectPath, const ResolvedProfile& profile);

		static str BuildInfoPlist(std::string_view displayName, std::string_view executableName, std::string_view bundleId,
								  std::string_view version, u32 buildNumber, std::string_view minimumVersion,
								  std::string_view orientation, bool hasIcon);

		static bool ExtractEntitlementsFromProfilePlist(std::string_view cmsPlist, str& outEntitlementsPlist);

		static bool PackageIpa(const str& appBundlePath, const str& ipaOutputPath, str& outError);

		std::string_view GetId() const override { return Id; }
		std::string_view GetDisplayName() const override { return "iOS"; }
		bool RequiresMonotonicBuildNumber() const override { return true; }
		TextureFamily GetTextureFamily() const override { return TextureFamily::Mobile; }
		ShaderTarget GetShaderTarget() const override { return ShaderTarget::MSL; }

		bool IsAvailable(str& outReason) const override;
		void DescribeSettings(Vector<BuildSettingDesc>& out) const override;
		void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const override;
		void ConfigurePipeline(BuildContext& context) const override;
		str GetLaunchCommand(const BuildContext& context) const override;
		const IBuildDeviceRunner* GetDeviceRunner() const override;
		bool HasSettingChoices(std::string_view key) const override;
		void ListSettingChoices(std::string_view key, const str& projectPath, const ResolvedProfile& profile,
								Vector<BuildSettingChoice>& out) const override;
		str GetSettingBrowseFolder(std::string_view key, const str& projectPath,
								   const ResolvedProfile& profile) const override;
		void GatherCompanionUpdates(std::string_view key, std::string_view value, const str& projectPath,
									const ResolvedProfile& profile,
									Vector<BuildSettingAssignment>& out) const override;
	};

} // namespace Shalltear
