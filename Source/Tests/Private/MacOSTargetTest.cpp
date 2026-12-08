#include "TestsPCH.h"

#include "BuildIcon.h"
#include "ScopedSettingsStore.h"
#include "Targets/MacOSTarget.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include <cstring>

using namespace Shalltear;

namespace {

	const BuildSettingDesc* FindSetting(const Vector<BuildSettingDesc>& schema, std::string_view key) {
		for (const BuildSettingDesc& desc : schema) {
			if (desc.key == key) {
				return &desc;
			}
		}
		return nullptr;
	}

	ResolvedSetting MakeSetting(const char* key, BuildSettingType type, const char* value, const char* source) {
		ResolvedSetting setting;
		setting.key = key;
		setting.type = type;
		setting.value = value;
		setting.rawValue = value;
		setting.source = source;
		return setting;
	}

	bool HasIssueFor(const Vector<BuildIssue>& issues, BuildIssueSeverity severity, std::string_view key, std::string_view needle) {
		for (const BuildIssue& issue : issues) {
			if (issue.severity == severity && issue.key == key && issue.message.find(needle) != str::npos) {
				return true;
			}
		}
		return false;
	}

} // anonymous namespace

TEST(MacOSTargetTest, TargetsAreRegisteredAndDefaultOnMacOS) {
	const IBuildTarget* desktop = BuildTargetRegistry::Find("MacOS");
	const IBuildTarget* server = BuildTargetRegistry::Find("MacOSServer");
	ASSERT_NE(desktop, nullptr);
	ASSERT_NE(server, nullptr);
	EXPECT_EQ(desktop->GetDisplayName(), "macOS");
	EXPECT_EQ(server->GetDisplayName(), "macOS Dedicated Server");
	EXPECT_EQ(desktop->GetShaderTarget(), ShaderTarget::MSL);
	EXPECT_EQ(server->GetShaderTarget(), ShaderTarget::MSL);

	str reason;
	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		EXPECT_TRUE(desktop->IsAvailable(reason)) << reason;
		EXPECT_TRUE(server->IsAvailable(reason)) << reason;
		EXPECT_EQ(BuildTargetRegistry::GetDefaultTargetId(), "MacOS");
	} else {
		EXPECT_FALSE(desktop->IsAvailable(reason));
		EXPECT_NE(reason.find("macOS host"), str::npos) << reason;
	}
}

TEST(MacOSTargetTest, SchemaAndLaunchCommandsMatchTargetSemantics) {
	Vector<BuildSettingDesc> desktopSchema{GetMemoryResource(MemTag::Editor)};
	BuildTargetRegistry::GetSchemaFor("MacOS", desktopSchema);
	ASSERT_NE(FindSetting(desktopSchema, "bundleId"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "minimumOSVersion"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "signingIdentity"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "packageAsAppBundle"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "copyDebugSymbols"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "singleFile"), nullptr);
	ASSERT_NE(FindSetting(desktopSchema, "icon"), nullptr);
	EXPECT_EQ(FindSetting(desktopSchema, "minimumOSVersion")->defaultValue, "14.0");
	EXPECT_EQ(FindSetting(desktopSchema, "signingIdentity")->defaultValue, "-");
	EXPECT_EQ(FindSetting(desktopSchema, "packageAsAppBundle")->defaultValue, "true");

	Vector<BuildSettingDesc> serverSchema{GetMemoryResource(MemTag::Editor)};
	BuildTargetRegistry::GetSchemaFor("MacOSServer", serverSchema);
	EXPECT_EQ(FindSetting(serverSchema, "packageAsAppBundle"), nullptr);
	EXPECT_EQ(FindSetting(serverSchema, "icon"), nullptr);
	EXPECT_NE(FindSetting(serverSchema, "signingIdentity"), nullptr);
	EXPECT_NE(FindSetting(serverSchema, "singleFile"), nullptr);

	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		const IBuildTarget* desktop = BuildTargetRegistry::Find("MacOS");
		const IBuildTarget* server = BuildTargetRegistry::Find("MacOSServer");
		ResolvedProfile bundled;
		bundled.target = "MacOS";
		bundled.settings.push_back(MakeSetting("packageAsAppBundle", BuildSettingType::Bool, "true", "MacOS"));
		BuildContext context;
		context.profile = &bundled;
		context.target = desktop;
		context.stagingDir = "/tmp/Out";
		context.executableName = "Demo";
		EXPECT_EQ(desktop->GetLaunchCommand(context), "\"/tmp/Out/Demo.app/Contents/MacOS/Demo\"");

		ResolvedProfile bare;
		bare.target = "MacOS";
		bare.settings.push_back(MakeSetting("packageAsAppBundle", BuildSettingType::Bool, "false", "MacOS"));
		context.profile = &bare;
		EXPECT_EQ(desktop->GetLaunchCommand(context), "\"/tmp/Out/Demo\"");

		ResolvedProfile single;
		single.target = "MacOS";
		single.settings.push_back(MakeSetting("singleFile", BuildSettingType::Bool, "true", "MacOS"));
		single.settings.push_back(MakeSetting("packageAsAppBundle", BuildSettingType::Bool, "true", "MacOS"));
		context.profile = &single;
		EXPECT_EQ(desktop->GetLaunchCommand(context), "\"/tmp/Out/Demo\"");

		context.target = server;
		context.executableName = "DemoServer";
		EXPECT_EQ(server->GetLaunchCommand(context), "\"/tmp/Out/DemoServer\"");
	}
}

TEST(MacOSTargetTest, ValidatesBundleIdentifierMinimumOSAndSigning) {
	const IBuildTarget* desktop = BuildTargetRegistry::Find("MacOS");
	ASSERT_NE(desktop, nullptr);

	ResolvedProfile bad;
	bad.name = "BadMacOS";
	bad.target = "MacOS";
	bad.settings.push_back(MakeSetting("bundleId", BuildSettingType::String, "not_a_bundle_id", "BadMacOS"));
	bad.settings.push_back(MakeSetting("minimumOSVersion", BuildSettingType::String, "13.5", "BadMacOS"));
	bad.settings.push_back(MakeSetting("singleFile", BuildSettingType::Bool, "true", "BadMacOS"));
	bad.settings.push_back(MakeSetting("signingIdentity", BuildSettingType::String, "Developer ID Application: Test", "BadMacOS"));

	Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
	desktop->Validate("", bad, issues);
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Error, "bundleId", "bundle identifier"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Error, "minimumOSVersion", "14.0"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Warning, "signingIdentity", "single-file"));

	ResolvedProfile good;
	good.name = "GoodMacOS";
	good.target = "MacOS";
	good.settings.push_back(MakeSetting("bundleId", BuildSettingType::String, "com.example.demo-game", "GoodMacOS"));
	good.settings.push_back(MakeSetting("minimumOSVersion", BuildSettingType::String, "14.0", "GoodMacOS"));
	issues.clear();
	desktop->Validate("", good, issues);
	EXPECT_FALSE(HasIssueFor(issues, BuildIssueSeverity::Error, "bundleId", ""));
	EXPECT_FALSE(HasIssueFor(issues, BuildIssueSeverity::Error, "minimumOSVersion", ""));
}

TEST(MacOSTargetTest, BuildIconWritesValidIcnsContainer) {
	TextureAsset source;
	source.size = Vec2I(64, 64);
	source.format = RHI::Format::RGBA8SRGB;
	source.pixels.assign(64u * 64u * 4u, 255u);
	for (size_t i = 0; i < source.pixels.size(); i += 4) {
		source.pixels[i + 0] = 32;
		source.pixels[i + 1] = 128;
		source.pixels[i + 2] = 224;
		source.pixels[i + 3] = 255;
	}

	Vector<u8> icns{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(BuildIcon::WriteIcns(source, icns));
	ASSERT_GT(icns.size(), 16u);
	EXPECT_EQ(std::memcmp(icns.data(), "icns", 4), 0);
	const u32 encodedSize = (static_cast<u32>(icns[4]) << 24) | (static_cast<u32>(icns[5]) << 16) |
							(static_cast<u32>(icns[6]) << 8) | static_cast<u32>(icns[7]);
	EXPECT_EQ(encodedSize, static_cast<u32>(icns.size()));

	size_t cursor = 8;
	u32 chunkCount = 0;
	while (cursor + 8 <= icns.size()) {
		const u32 chunkSize = (static_cast<u32>(icns[cursor + 4]) << 24) | (static_cast<u32>(icns[cursor + 5]) << 16) |
							  (static_cast<u32>(icns[cursor + 6]) << 8) | static_cast<u32>(icns[cursor + 7]);
		ASSERT_GE(chunkSize, 16u);
		ASSERT_LE(cursor + chunkSize, icns.size());
		static constexpr u8 PNG_SIG[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
		EXPECT_EQ(std::memcmp(icns.data() + cursor + 8, PNG_SIG, 8), 0);
		cursor += chunkSize;
		++chunkCount;
	}
	EXPECT_EQ(cursor, icns.size());
	EXPECT_EQ(chunkCount, 11u);
}

TEST(MacOSTargetTest, PackageStepScopedToMacOSTargets) {
	BuildStepRegistry::Shutdown();
	BuildStepRegistry::RegisterBuiltIns();

	Vector<BuildStepDesc> macSteps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(macSteps, "MacOS");
	bool hasMacPackage = false;
	for (const BuildStepDesc& step : macSteps) {
		if (step.name == "macos-package" && step.phase == BuildPhase::Package) {
			hasMacPackage = true;
		}
	}
	EXPECT_TRUE(hasMacPackage);

	Vector<BuildStepDesc> winSteps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(winSteps, "Windows");
	for (const BuildStepDesc& step : winSteps) {
		EXPECT_NE(step.name, "macos-package");
		EXPECT_NE(step.name, "macos-server-package");
	}
}
