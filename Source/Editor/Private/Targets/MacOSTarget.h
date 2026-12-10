#pragma once

#include "Shalltear/Editor/BuildTarget.h"

namespace Shalltear {

	class MacOSTarget : public IBuildTarget {
	public:
		static constexpr std::string_view Triple = "arm64-apple-macos14.0";

		static void RegisterSteps();

		std::string_view GetId() const override { return "MacOS"; }
		std::string_view GetDisplayName() const override { return "macOS"; }
		ShaderTarget GetShaderTarget() const override { return ShaderTarget::MSL; }

		bool IsAvailable(str& outReason) const override;
		void DescribeSettings(Vector<BuildSettingDesc>& out) const override;
		void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const override;
		void ConfigurePipeline(BuildContext& context) const override;
		str GetLaunchCommand(const BuildContext& context) const override;
		bool HasSettingChoices(std::string_view key) const override;
		void ListSettingChoices(std::string_view key, const str& projectPath, const ResolvedProfile& profile,
								Vector<BuildSettingChoice>& out) const override;
	};

	class MacOSServerTarget : public MacOSTarget {
	public:
		std::string_view GetId() const override { return "MacOSServer"; }
		std::string_view GetDisplayName() const override { return "macOS Dedicated Server"; }

		void DescribeSettings(Vector<BuildSettingDesc>& out) const override;
		void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const override;
		void ConfigurePipeline(BuildContext& context) const override;
		str GetLaunchCommand(const BuildContext& context) const override;
	};

} // namespace Shalltear
