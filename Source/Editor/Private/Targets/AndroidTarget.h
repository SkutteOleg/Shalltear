#pragma once

#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear {

	struct SHALLTEAR_EDITOR_API AndroidTools {
		str root;
		str aapt2;
		str zipalign;
		str apksigner;
		str d8;
		str androidJar;
		str java;
		str keytool;
		str jarsigner;
		str bundletool;
		str adb;
		str validationLayer;
		str ndk;
		// ANDROID_HOME and JAVA_HOME for Gradle
		str sdkRoot;
		str jdkHome;
		str buildToolsVersion;
		// Gradle's home folder
		str gradle;
		str gradleVersion;
		str gradleURL;
		str gradleSHA256;
		str gradlePluginVersion;
		i32 minAPI = 0;
		i32 targetAPI = 0;
		// Google Play's size limits (from AndroidVersions.json)
		u32 apkMegabytes = 0;
		u32 baseModuleMegabytes = 0;
		u32 assetPackMegabytes = 0;
		Vector<str> missing;

		static AndroidTools Locate();
		static str FindVersions(str& outCheckout);
		static void SetCheckout(const str& checkout);
	};

	class SHALLTEAR_EDITOR_API AndroidTarget : public IBuildTarget {
	public:
		static constexpr std::string_view Id = "Android";

		std::string_view GetId() const override { return Id; }
		std::string_view GetDisplayName() const override { return "Android"; }

		bool IsAvailable(str& outReason) const override;
		bool RequiresMonotonicBuildNumber() const override { return true; }
		TextureFamily GetTextureFamily() const override { return TextureFamily::Mobile; }
		void DescribeSettings(Vector<BuildSettingDesc>& out) const override;
		void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const override;
		void ConfigurePipeline(BuildContext& context) const override;
		str GetLaunchCommand(const BuildContext& context) const override;
		const IBuildDeviceRunner* GetDeviceRunner() const override;

		static bool IsValidPackageName(std::string_view name);
		static bool IsEnvironmentReference(std::string_view value);
		static str ExpandEnvironment(const str& raw);
		static str TripleFor(std::string_view architecture);
		static str ResolvePackageName(const str& projectPath, const ResolvedProfile& profile);
		static void RegisterSteps();
		static void RegisterIssueActions();
	};

} // namespace Shalltear
