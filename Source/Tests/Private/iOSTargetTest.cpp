#include "TestsPCH.h"

#include "TestPlatform.h"
#include "ZipWriter.h"
#include "Apple/AppleSigning.h"
#include "Platform/EditorPlatform.h"
#include "iOS/iOSDevices.h"
#include "iOS/iOSXcodeProject.h"
#include "Targets/iOSTarget.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	const BuildSettingDesc* FindSetting(const Vector<BuildSettingDesc>& schema, std::string_view key) {
		for (const BuildSettingDesc& desc : schema) {
			if (desc.key == key) {
				return &desc;
			}
		}
		return nullptr;
	}

	bool HasIssueFor(const Vector<BuildIssue>& issues, BuildIssueSeverity severity, std::string_view key, std::string_view needle) {
		for (const BuildIssue& issue : issues) {
			if (issue.severity == severity && issue.key == key && issue.message.find(needle) != str::npos) {
				return true;
			}
		}
		return false;
	}

	class iOSTargetTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() /
					("shalltear_iostarget_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1))) / "PocketGame";
			fs::create_directories(_root / "Assets");
			std::ofstream(_root / "Project.ini") << "[Project]\nname = Pocket Demo\n";
		}

		void TearDown() override {
			BuildTargetRegistry::Shutdown();
			BuildStepRegistry::Shutdown();
			std::error_code ec;
			fs::remove_all(_root.parent_path(), ec);
		}

		str Root() const { return _root.generic_string(); }

		ResolvedProfile Resolve(std::initializer_list<std::pair<const char*, const char*>> settings) const {
			BuildProfile profile;
			profile.name = "iOSProfile";
			profile.target = str(iOSTarget::Id);
			for (const auto& [key, value] : settings) {
				profile.SetString(key, value);
			}
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(Root(), "iOSProfile"), profile));
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildTargetRegistry::GetSchemaFor(iOSTarget::Id, schema);
			ResolvedProfile resolved;
			BuildProfileOps::ResolveProfile(Root(), "iOSProfile", schema, resolved);
			return resolved;
		}
	};

} // anonymous namespace

TEST_F(iOSTargetTest, TargetIsRegisteredAndScopedCorrectly) {
	const IBuildTarget* target = BuildTargetRegistry::Find("iOS");
	ASSERT_NE(target, nullptr);
	EXPECT_EQ(target->GetId(), "iOS");
	EXPECT_EQ(target->GetDisplayName(), "iOS");
	EXPECT_TRUE(target->RequiresMonotonicBuildNumber());
	EXPECT_EQ(target->GetTextureFamily(), TextureFamily::Mobile);
	EXPECT_EQ(target->GetShaderTarget(), ShaderTarget::MSL);
	EXPECT_NE(target->GetDeviceRunner(), nullptr);
	EXPECT_FALSE(target->GetDeviceRunner()->IsRunning());

	str reason;
	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		EXPECT_TRUE(target->IsAvailable(reason)) << reason;
	} else {
		EXPECT_FALSE(target->IsAvailable(reason));
		EXPECT_NE(reason.find("macOS host"), str::npos) << reason;
	}

	BuildStepRegistry::Shutdown();
	BuildStepRegistry::RegisterBuiltIns();
	Vector<BuildStepDesc> iosSteps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(iosSteps, "iOS");
	bool hasPackageStep = false;
	for (const BuildStepDesc& step : iosSteps) {
		if (step.name == "ios-package" && step.phase == BuildPhase::Package) {
			hasPackageStep = true;
		}
	}
	EXPECT_TRUE(hasPackageStep);

	Vector<BuildStepDesc> macSteps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(macSteps, "MacOS");
	for (const BuildStepDesc& step : macSteps) {
		EXPECT_NE(step.name, "ios-package");
	}
}

TEST_F(iOSTargetTest, SchemaRoundTripsThroughProfile) {
	Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
	BuildTargetRegistry::GetSchemaFor("iOS", schema);
	ASSERT_NE(FindSetting(schema, "bundleId"), nullptr);
	ASSERT_NE(FindSetting(schema, "targetSDK"), nullptr);
	ASSERT_NE(FindSetting(schema, "minimumOSVersion"), nullptr);
	ASSERT_NE(FindSetting(schema, "orientation"), nullptr);
	ASSERT_NE(FindSetting(schema, "signingIdentity"), nullptr);
	ASSERT_NE(FindSetting(schema, "provisioningProfile"), nullptr);
	ASSERT_NE(FindSetting(schema, "teamId"), nullptr);
	ASSERT_NE(FindSetting(schema, "packageFormat"), nullptr);
	ASSERT_NE(FindSetting(schema, "exportXcodeProject"), nullptr);
	ASSERT_NE(FindSetting(schema, "copyDebugSymbols"), nullptr);
	ASSERT_NE(FindSetting(schema, "launchArguments"), nullptr);
	ASSERT_NE(FindSetting(schema, "icon"), nullptr);
	EXPECT_EQ(FindSetting(schema, "targetSDK")->defaultValue, "Device");
	EXPECT_EQ(FindSetting(schema, "minimumOSVersion")->defaultValue, "17.0");
	EXPECT_EQ(FindSetting(schema, "packageFormat")->defaultValue, "App");

	const ResolvedProfile resolved = Resolve({
		{"bundleId", "dev.studio.pocket"},
		{"targetSDK", "Simulator"},
		{"minimumOSVersion", "18.0"},
		{"orientation", "LandscapeLeft"},
		{"packageFormat", "IPA"},
		{"exportXcodeProject", "true"},
	});
	EXPECT_EQ(resolved.Find("bundleId")->value, "dev.studio.pocket");
	EXPECT_EQ(resolved.Find("targetSDK")->value, "Simulator");
	EXPECT_EQ(resolved.Find("minimumOSVersion")->value, "18.0");
	EXPECT_EQ(resolved.Find("orientation")->value, "LandscapeLeft");
	EXPECT_EQ(resolved.Find("packageFormat")->value, "IPA");
	EXPECT_EQ(resolved.Find("exportXcodeProject")->value, "true");
	EXPECT_EQ(iOSTarget::TripleFor("Device"), "arm64-apple-ios17.0");
	EXPECT_EQ(iOSTarget::TripleFor("Simulator"), "arm64-apple-ios17.0-simulator");
	EXPECT_EQ(iOSTarget::ResolveBundleIdentifier(Root(), Resolve({})), "com.shalltear.pocketdemo");
}

TEST_F(iOSTargetTest, ValidatesBundleIdVersionProvisioningAndReleaseWarnings) {
	const IBuildTarget* target = BuildTargetRegistry::Find("iOS");
	ASSERT_NE(target, nullptr);

	EXPECT_TRUE(iOSTarget::IsValidBundleIdentifier("com.company.my-game"));
	EXPECT_FALSE(iOSTarget::IsValidBundleIdentifier("nodot"));
	EXPECT_FALSE(iOSTarget::IsValidBundleIdentifier(".com.app"));
	EXPECT_FALSE(iOSTarget::IsValidBundleIdentifier("com.app."));
	EXPECT_FALSE(iOSTarget::IsValidBundleIdentifier("com..app"));
	EXPECT_FALSE(iOSTarget::IsValidBundleIdentifier("com.app_bad"));

	EXPECT_TRUE(iOSTarget::IsValidMinimumVersion("17.0"));
	EXPECT_TRUE(iOSTarget::IsValidMinimumVersion("18.2.1"));
	EXPECT_FALSE(iOSTarget::IsValidMinimumVersion("16.4"));
	EXPECT_FALSE(iOSTarget::IsValidMinimumVersion("17."));
	EXPECT_FALSE(iOSTarget::IsValidMinimumVersion(""));

	const ResolvedProfile bad = Resolve({
		{"bundleId", "bad_bundle"},
		{"minimumOSVersion", "16.0"},
		{"provisioningProfile", "missing.mobileprovision"},
		{"configuration", "Debug"},
	});
	Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
	target->Validate(Root(), bad, issues);
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Error, "bundleId", "bundle identifier"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Error, "minimumOSVersion", "17.0"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Error, "provisioningProfile", "was not found"));

	const ResolvedProfile releaseUnsigned = Resolve({
		{"targetSDK", "Device"},
		{"configuration", "Release"},
	});
	issues.clear();
	target->Validate(Root(), releaseUnsigned, issues);
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Warning, "bundleId", "defaulting"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Warning, "signingIdentity", "ad-hoc"));
	EXPECT_TRUE(HasIssueFor(issues, BuildIssueSeverity::Warning, "provisioningProfile", "provisioningProfile"));
}

TEST_F(iOSTargetTest, BuildsInfoPlistAndExtractsEntitlements) {
	const str plist = iOSTarget::BuildInfoPlist("Pocket & Demo", "PocketDemo", "com.studio.pocket",
												"1.2.3", 42, "17.4", "Portrait", true);
	EXPECT_NE(plist.find("<string>Pocket &amp; Demo</string>"), str::npos);
	EXPECT_NE(plist.find("<string>PocketDemo</string>"), str::npos);
	EXPECT_NE(plist.find("<string>com.studio.pocket</string>"), str::npos);
	EXPECT_NE(plist.find("<string>1.2.3</string>"), str::npos);
	EXPECT_NE(plist.find("<string>42</string>"), str::npos);
	EXPECT_NE(plist.find("<key>MinimumOSVersion</key>\n\t<string>17.4</string>"), str::npos);
	EXPECT_NE(plist.find("<key>LSRequiresIPhoneOS</key>\n\t<true/>"), str::npos);
	EXPECT_NE(plist.find("<key>UILaunchScreen</key>\n\t<dict/>"), str::npos);
	EXPECT_NE(plist.find("<string>metal</string>"), str::npos);
	EXPECT_NE(plist.find("<string>UIInterfaceOrientationPortrait</string>"), str::npos);
	EXPECT_EQ(plist.find("UIInterfaceOrientationLandscapeLeft"), str::npos);
	EXPECT_NE(plist.find("<key>CFBundleIcons</key>"), str::npos);

	// ScreenOrientation::LandscapeLeft (top edge left) maps to UIKit LandscapeRight (matches iOSApplication.mm)
	const str leftPlist = iOSTarget::BuildInfoPlist("PocketDemo", "PocketDemo", "com.studio.pocket",
													"1.0", 1, "17.0", "LandscapeLeft", false);
	EXPECT_NE(leftPlist.find("<string>UIInterfaceOrientationLandscapeRight</string>"), str::npos);
	EXPECT_EQ(leftPlist.find("<string>UIInterfaceOrientationLandscapeLeft</string>"), str::npos);

	const str rightPlist = iOSTarget::BuildInfoPlist("PocketDemo", "PocketDemo", "com.studio.pocket",
													 "1.0", 1, "17.0", "LandscapeRight", false);
	EXPECT_NE(rightPlist.find("<string>UIInterfaceOrientationLandscapeLeft</string>"), str::npos);
	EXPECT_EQ(rightPlist.find("<string>UIInterfaceOrientationLandscapeRight</string>"), str::npos);

	const str mockCms = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
	<key>AppIDName</key>
	<string>Demo</string>
	<key>Entitlements</key>
	<dict>
		<key>application-identifier</key>
		<string>ABCDE12345.com.studio.pocket</string>
		<key>get-task-allow</key>
		<true/>
		<key>nested</key>
		<dict>
			<key>flag</key>
			<true/>
		</dict>
	</dict>
	<key>Name</key>
	<string>Dev Profile</string>
</dict>
</plist>)";
	str entitlements;
	ASSERT_TRUE(iOSTarget::ExtractEntitlementsFromProfilePlist(mockCms, entitlements));
	EXPECT_NE(entitlements.find("<key>application-identifier</key>"), str::npos);
	EXPECT_NE(entitlements.find("<key>nested</key>"), str::npos);
	EXPECT_EQ(entitlements.find("<key>AppIDName</key>"), str::npos);
	EXPECT_EQ(entitlements.find("<key>Name</key>"), str::npos);

	str missing;
	EXPECT_FALSE(iOSTarget::ExtractEntitlementsFromProfilePlist("<plist><dict></dict></plist>", missing));
}

TEST_F(iOSTargetTest, ParsesSimctlAndDevicectlAndChoosesTargetDevice) {
	const str simctlJSON = R"({
		"devices": {
			"com.apple.CoreSimulator.SimRuntime.watchOS-11-0": [
				{ "udid": "WATCH-1", "name": "Apple Watch", "state": "Shutdown", "isAvailable": true }
			],
			"com.apple.CoreSimulator.SimRuntime.iOS-26-2": [
				{ "udid": "SIM-UNAVAIL", "name": "Old iPhone", "state": "Shutdown", "isAvailable": false },
				{ "udid": "SIM-OFF", "name": "iPhone 17", "state": "Shutdown", "isAvailable": true },
				{ "udid": "SIM-BOOT", "name": "iPhone 17 Pro", "state": "Booted", "isAvailable": true }
			]
		}
	})";
	const str devicectlJSON = R"({
		"result": {
			"devices": [
				{
					"identifier": "DEV-MAC",
					"hardwareProperties": { "platform": "macOS", "udid": "MAC-1" },
					"deviceProperties": { "name": "Workstation" },
					"connectionProperties": { "pairingState": "paired", "tunnelState": "connected" }
				},
				{
					"identifier": "DEV-OFFLINE",
					"hardwareProperties": { "platform": "iOS", "udid": "IOS-OFF", "marketingName": "iPhone 13" },
					"deviceProperties": { "name": "Offline Phone", "osVersionNumber": "26.2" },
					"connectionProperties": { "pairingState": "paired", "tunnelState": "unavailable" }
				},
				{
					"identifier": "DEV-READY",
					"hardwareProperties": { "platform": "iOS", "udid": "IOS-ON", "marketingName": "iPhone 16 Pro" },
					"deviceProperties": { "name": "Lab Phone", "osVersionNumber": "26.2" },
					"connectionProperties": { "pairingState": "paired", "tunnelState": "connected", "transportType": "wired" }
				}
			]
		}
	})";

	Vector<iOSDevices::Device> devices{GetMemoryResource(MemTag::Editor)};
	iOSDevices::ParseDevicectlDevices(devicectlJSON, devices);
	iOSDevices::ParseSimctlDevices(simctlJSON, devices);
	ASSERT_EQ(devices.size(), 4u);

	iOSDevices::Device chosen;
	str error;
	ASSERT_TRUE(iOSDevices::ChooseDevice(devices, "", true, chosen, error)) << error;
	EXPECT_EQ(chosen.udid, "SIM-BOOT");
	EXPECT_EQ(chosen.kind, iOSDevices::DeviceKind::Simulator);
	EXPECT_NE(iOSDevices::DescribeDevice(chosen).find("Booted"), str::npos);

	ASSERT_TRUE(iOSDevices::ChooseDevice(devices, "", false, chosen, error)) << error;
	EXPECT_EQ(chosen.identifier, "DEV-READY");
	EXPECT_EQ(chosen.kind, iOSDevices::DeviceKind::Physical);

	EXPECT_FALSE(iOSDevices::ChooseDevice(devices, "DEV-OFFLINE", false, chosen, error));
	EXPECT_NE(error.find("isn't ready"), str::npos);

	EXPECT_FALSE(iOSDevices::ChooseDevice(devices, "UNKNOWN-ID", true, chosen, error));
	EXPECT_NE(error.find("was not found"), str::npos);

	// when no Simulator is booted, prefer the newest numeric iOS runtime and iPhone over iPad
	const str multiRuntimeJSON = R"({
		"devices": {
			"com.apple.CoreSimulator.SimRuntime.iOS-16-4": [
				{ "udid": "SIM-OLD", "name": "iPhone 14", "state": "Shutdown", "isAvailable": true }
			],
			"com.apple.CoreSimulator.SimRuntime.iOS-18-2": [
				{ "udid": "SIM-IPAD", "name": "iPad Pro", "state": "Shutdown", "isAvailable": true },
				{ "udid": "SIM-IPHONE", "name": "iPhone 16 Pro", "state": "Shutdown", "isAvailable": true }
			],
			"com.apple.CoreSimulator.SimRuntime.iOS-9-3": [
				{ "udid": "SIM-LEGACY", "name": "iPhone 6s", "state": "Shutdown", "isAvailable": true }
			]
		}
	})";
	Vector<iOSDevices::Device> multiDevices{GetMemoryResource(MemTag::Editor)};
	iOSDevices::ParseSimctlDevices(multiRuntimeJSON, multiDevices);
	ASSERT_EQ(multiDevices.size(), 4u);
	ASSERT_TRUE(iOSDevices::ChooseDevice(multiDevices, "", true, chosen, error)) << error;
	EXPECT_EQ(chosen.udid, "SIM-IPHONE");
}

TEST_F(iOSTargetTest, PackagesIpaWithPayloadLayoutAndExecutablePermissions) {
	const fs::path appDir = _root / "Stage" / "PocketDemo.app";
	fs::create_directories(appDir / "Data");
	std::ofstream(appDir / "PocketDemo", std::ios::binary) << "MACH-O-PAYLOAD";
	std::ofstream(appDir / "Info.plist", std::ios::binary) << "<plist/>";
	std::ofstream(appDir / "Data" / "Content.slpak", std::ios::binary) << "SLPAK123";

	const fs::path ipaPath = _root / "Out" / "PocketDemo.ipa";
	str error;
	ASSERT_TRUE(iOSTarget::PackageIpa(appDir.generic_string(), ipaPath.generic_string(), error)) << error;

	ZipReader reader;
	ASSERT_TRUE(reader.Open(ipaPath.generic_string(), error)) << error;
	ASSERT_EQ(reader.GetEntries().size(), 3u);

	bool sawExe = false;
	bool sawPak = false;
	for (const ZipEntryInfo& entry : reader.GetEntries()) {
		if (entry.name == "Payload/PocketDemo.app/PocketDemo") {
			sawExe = true;
			EXPECT_EQ(ZipReader::GetUnixMode(entry) & 0777u, 0755u);
		} else if (entry.name == "Payload/PocketDemo.app/Data/Content.slpak") {
			sawPak = true;
			EXPECT_EQ(ZipReader::GetUnixMode(entry) & 0777u, 0644u);
			Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
			ASSERT_TRUE(reader.Read(entry, bytes, error)) << error;
			EXPECT_EQ(str(reinterpret_cast<const char*>(bytes.data()), bytes.size()), "SLPAK123");
		}
	}
	EXPECT_TRUE(sawExe);
	EXPECT_TRUE(sawPak);

	// trailing slash on appBundlePath must not corrupt Payload/<Name>.app/ paths or executable permissions
	const fs::path trailingIpa = _root / "Out" / "PocketDemoTrailing.ipa";
	ASSERT_TRUE(iOSTarget::PackageIpa(appDir.generic_string() + "/", trailingIpa.generic_string(), error)) << error;
	ZipReader trailingReader;
	ASSERT_TRUE(trailingReader.Open(trailingIpa.generic_string(), error)) << error;
	bool sawTrailingExe = false;
	for (const ZipEntryInfo& entry : trailingReader.GetEntries()) {
		if (entry.name == "Payload/PocketDemo.app/PocketDemo") {
			sawTrailingExe = true;
			EXPECT_EQ(ZipReader::GetUnixMode(entry) & 0777u, 0755u);
		}
	}
	EXPECT_TRUE(sawTrailingExe);

	// valid extraction succeeds and preserves executable mode
	const fs::path extractedDir = _root / "Out" / "Extracted";
	str extractedApp;
	ASSERT_TRUE(iOSDevices::ExtractAppFromIpa(trailingIpa.generic_string(), extractedDir.generic_string(), extractedApp, error)) << error;
	EXPECT_TRUE(fs::is_regular_file(fs::path(extractedApp) / "PocketDemo"));

	// Zip-Slip entries under Payload/ must be refused without writing outside the extraction root
	const fs::path evilIpa = _root / "Out" / "Evil.ipa";
	const fs::path escapeTarget = _root / "Out" / "escaped.txt";
	fs::remove(escapeTarget);
	{
		ZipWriter evil;
		evil.AddFile("Payload/../../escaped.txt", (appDir / "Info.plist").generic_string(), 1, 0100644u);
		ASSERT_TRUE(evil.Finish(evilIpa.generic_string(), error)) << error;
	}
	const fs::path evilExtractDir = _root / "Out" / "EvilExtract";
	EXPECT_FALSE(iOSDevices::ExtractAppFromIpa(evilIpa.generic_string(), evilExtractDir.generic_string(), extractedApp, error));
	EXPECT_FALSE(fs::exists(escapeTarget));
}

TEST_F(iOSTargetTest, ConfiguresDeploymentTargetSplitsSDKCachesAndChecksLaunchCommand) {
	const IBuildTarget* target = BuildTargetRegistry::Find("iOS");
	ASSERT_NE(target, nullptr);

	const ResolvedProfile deviceProfile = Resolve({
		{"bundleId", "dev.studio.pocket"},
		{"targetSDK", "Device"},
		{"minimumOSVersion", "18.2"},
	});
	const ResolvedProfile simProfile = Resolve({
		{"bundleId", "dev.studio.pocket"},
		{"targetSDK", "Simulator"},
		{"minimumOSVersion", "18.2"},
	});

	BuildContext deviceCtx;
	deviceCtx.projectRoot = Root();
	deviceCtx.profile = &deviceProfile;
	deviceCtx.executableName = "PocketDemo";
	deviceCtx.intermediateDir = (_root / "Intermediate").generic_string();
	deviceCtx.stagingDir = (_root / "Out").generic_string();
	target->ConfigurePipeline(deviceCtx);

	BuildContext simCtx;
	simCtx.projectRoot = Root();
	simCtx.profile = &simProfile;
	simCtx.executableName = "PocketDemo";
	simCtx.intermediateDir = (_root / "Intermediate").generic_string();
	simCtx.stagingDir = (_root / "Out").generic_string();
	target->ConfigurePipeline(simCtx);

	EXPECT_NE(deviceCtx.intermediateDir, simCtx.intermediateDir);
	EXPECT_NE(deviceCtx.intermediateDir.find("/iphoneos"), str::npos);
	EXPECT_NE(simCtx.intermediateDir.find("/iphonesimulator"), str::npos);

	auto hasDef = [](const Vector<str>& defs, std::string_view expected) {
		return std::find(defs.begin(), defs.end(), expected) != defs.end();
	};
	EXPECT_TRUE(hasDef(deviceCtx.configureDefinitions, "SHALLTEAR_IOS_PLATFORM=OS"));
	EXPECT_TRUE(hasDef(deviceCtx.configureDefinitions, "SHALLTEAR_IOS_DEPLOYMENT_TARGET=18.2"));
	EXPECT_TRUE(hasDef(simCtx.configureDefinitions, "SHALLTEAR_IOS_PLATFORM=SIMULATOR"));
	EXPECT_TRUE(hasDef(simCtx.configureDefinitions, "SHALLTEAR_IOS_DEPLOYMENT_TARGET=18.2"));

	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		const str simLaunch = target->GetLaunchCommand(simCtx);
		EXPECT_NE(simLaunch.find(QuoteCommandArgument(EditorPlatform::FindSystemTool("xcrun"))), str::npos) << simLaunch;
		EXPECT_NE(simLaunch.find("simctl launch --console-pty booted"), str::npos);
		const str deviceLaunch = target->GetLaunchCommand(deviceCtx);
		EXPECT_TRUE(deviceLaunch.empty() || deviceLaunch.find("--device ") != str::npos) << deviceLaunch;
	}
}

TEST_F(iOSTargetTest, ExportsXcodeProjectAndParsesNinjaManifest) {
	EXPECT_EQ(iOSXcodeProject::MakeObjectId("stable-key").size(), 24u);
	EXPECT_EQ(iOSXcodeProject::MakeObjectId("stable-key"), iOSXcodeProject::MakeObjectId("stable-key"));
	EXPECT_NE(iOSXcodeProject::MakeObjectId("key-a"), iOSXcodeProject::MakeObjectId("key-b"));

	const fs::path ninjaPath = _root / "Intermediate" / "build.ninja";
	fs::create_directories(ninjaPath.parent_path());
	std::ofstream(ninjaPath)
		<< "build stage/PocketDemo: CXX_EXECUTABLE_LINKER__PocketDemoPlayer_Debug CMakeFiles/PlayerMain.cpp.o /abs/GameScripts.o | GameLib/libPocketDemo.a\n"
		<< "  LINK_FLAGS = -Wl,-force_load,GameLib/libPocketDemo.a -miphoneos-version-min=17.0\n"
		<< "  LINK_LIBRARIES = GameLib/libPocketDemo.a /sdk/lib/ShalltearCore.a -framework Metal -framework UIKit -lz\n"
		<< "  TARGET_FILE = stage/PocketDemo\n";

	iOSXcodeProject::LinkManifest parsed;
	ASSERT_TRUE(iOSXcodeProject::ParseNinjaLinkManifest(ninjaPath.generic_string(), ninjaPath.parent_path().generic_string(), "PocketDemo", parsed));
	ASSERT_EQ(parsed.objects.size(), 2u);
	ASSERT_EQ(parsed.forceLoadLibraries.size(), 1u);
	EXPECT_NE(parsed.forceLoadLibraries[0].find("GameLib/libPocketDemo.a"), str::npos);
	ASSERT_EQ(parsed.libraries.size(), 1u);
	EXPECT_EQ(parsed.libraries[0], "/sdk/lib/ShalltearCore.a");
	ASSERT_EQ(parsed.frameworks.size(), 2u);
	EXPECT_EQ(parsed.frameworks[0], "Metal");
	EXPECT_EQ(parsed.frameworks[1], "UIKit");
	ASSERT_EQ(parsed.extraLinkerFlags.size(), 1u);
	EXPECT_EQ(parsed.extraLinkerFlags[0], "-lz");

	const fs::path exportDir = _root / "XcodeOut";
	fs::create_directories(exportDir / "Data");
	std::ofstream(exportDir / "Data" / "marker.txt") << "ok";
	const fs::path mainSource = exportDir / "main.mm";
	std::ofstream(mainSource) << "#import <UIKit/UIKit.h>\nint main(int argc, char* argv[]) { @autoreleasepool { return 0; } }\n";
	const fs::path plistPath = exportDir / "Info.plist";
	std::ofstream(plistPath) << iOSTarget::BuildInfoPlist("PocketDemo", "PocketDemo", "com.studio.pocket",
														  "1.0", 1, "17.0", "AutoRotation", false);

	iOSXcodeProject::ExportOptions options;
	options.projectName = "PocketDemo";
	options.executableName = "PocketDemo";
	options.bundleId = "com.studio.pocket";
	options.version = "1.0";
	options.buildNumber = 1;
	options.minimumVersion = "17.0";
	options.isSimulator = false;
	options.outputDirectory = exportDir.generic_string();
	options.infoPlistPath = plistPath.generic_string();
	options.sourceFiles.push_back(mainSource.generic_string());
	options.resourcePaths.push_back((exportDir / "Data").generic_string());
	options.link.frameworks.push_back("UIKit");
	options.link.frameworks.push_back("Foundation");

	str projectPath;
	str error;
	ASSERT_TRUE(iOSXcodeProject::ExportXcodeProject(options, projectPath, error)) << error;
	EXPECT_TRUE(fs::is_regular_file(fs::path(projectPath) / "project.pbxproj"));
	EXPECT_TRUE(fs::is_regular_file(fs::path(projectPath) / "xcshareddata" / "xcschemes" / "PocketDemo.xcscheme"));

	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		const fs::path derived = _root / "DerivedData";
		const str command = std::format(
			"xcodebuild -project {} -scheme PocketDemo -configuration Debug -destination generic/platform=iOS "
			"-derivedDataPath {} CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO build",
			QuoteCommandArgument(projectPath), QuoteCommandArgument(derived.generic_string()));
		ChildProcess child;
		ASSERT_TRUE(child.Start(command, exportDir.generic_string()));
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
		bool finished = false;
		while (!(finished = child.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
			child.DrainLines(lines);
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		if (!finished) {
			child.Kill();
		}
		child.DrainLines(lines);
		str output;
		for (const str& line : lines) {
			output += line + "\n";
		}
		ASSERT_TRUE(finished) << "xcodebuild timed out:\n"
							  << output;
		ASSERT_EQ(exitCode, 0) << "xcodebuild failed:\n"
							   << output;
		const fs::path builtApp = derived / "Build" / "Products" / "Debug-iphoneos" / "PocketDemo.app";
		EXPECT_TRUE(fs::is_regular_file(builtApp / "PocketDemo")) << output;
		EXPECT_TRUE(fs::is_regular_file(builtApp / "Data" / "marker.txt")) << output;
	}
}

TEST_F(iOSTargetTest, OpenSimulatorCommandTargetsBootedDevice) {
	const str openPrefix = QuoteCommandArgument(EditorPlatform::FindSystemTool("open")) + " -a Simulator";
	EXPECT_EQ(iOSDevices::BuildOpenSimulatorCommand(""), openPrefix);
	const str targeted = iOSDevices::BuildOpenSimulatorCommand("11111111-2222-3333-4444-555555555555");
	EXPECT_NE(targeted.find(openPrefix + " --args -CurrentDeviceUDID"), str::npos);
	EXPECT_NE(targeted.find("11111111-2222-3333-4444-555555555555"), str::npos);
}

TEST_F(iOSTargetTest, ParsesSigningIdentitiesAndMatchesCertificatesToProfiles) {
	// SHA-1("abc") = A9993E364706816ABA3E25717850C26C9CD0D89D (base64 "YWJj")
	// SHA-1("def") = 589C22335A381F122D129225F5C0BA3056ED5811 (base64 "ZGVm")
	const str securityOut =
		"  1) a9993e364706816aba3e25717850c26c9cd0d89d \"Apple Development: Studio Dev (DEV1111111)\"\n"
		"  2) 589C22335A381F122D129225F5C0BA3056ED5811 \"Apple Distribution: Studio Dist (TEAM123456)\"\n"
		"  3) 0000000000000000000000000000000000000000 \"Apple Development: Revoked (REV0000000)\" (CSSMERR_TP_CERT_REVOKED)\n"
		"     2 valid identities found\n";
	Vector<AppleSigning::SigningIdentity> identities{GetMemoryResource(MemTag::Editor)};
	AppleSigning::ParseSigningIdentities(securityOut, identities);
	ASSERT_EQ(identities.size(), 2u);
	EXPECT_EQ(identities[0].name, "Apple Development: Studio Dev (DEV1111111)");
	EXPECT_EQ(identities[0].thumbprint, "A9993E364706816ABA3E25717850C26C9CD0D89D");
	EXPECT_EQ(identities[1].name, "Apple Distribution: Studio Dist (TEAM123456)");
	EXPECT_EQ(identities[1].thumbprint, "589C22335A381F122D129225F5C0BA3056ED5811");

	const str cmsBlob = str("\x30\x82\x01\x00", 4) +
						"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
						"<plist version=\"1.0\"><dict>\n"
						"<key>Name</key><string>Studio Pocket Profile</string>\n"
						"<key>TeamName</key><string>Studio LLC</string>\n"
						"<key>TeamIdentifier</key><array><string>TEAM123456</string></array>\n"
						"<key>ExpirationDate</key><date>2030-06-15T12:00:00Z</date>\n"
						"<key>DeveloperCertificates</key><array><data>YWJj</data><data>ZGVm</data></array>\n"
						"<key>Entitlements</key><dict>\n"
						"<key>application-identifier</key><string>TEAM123456.com.studio.pocket</string>\n"
						"</dict>\n"
						"</dict></plist>\n" +
						str("\x00\x01", 2);
	const fs::path profileFile = _root / "sample.mobileprovision";
	{
		std::ofstream out(profileFile, std::ios::binary);
		out.write(cmsBlob.data(), static_cast<std::streamsize>(cmsBlob.size()));
	}

	constexpr i64 NOW_2026 = 1780000000;
	AppleSigning::ProvisioningProfileInfo exact;
	ASSERT_TRUE(AppleSigning::LoadProvisioningProfileFile(profileFile.generic_string(), exact, NOW_2026));
	EXPECT_EQ(exact.name, "Studio Pocket Profile");
	EXPECT_EQ(exact.teamId, "TEAM123456");
	EXPECT_EQ(exact.teamName, "Studio LLC");
	EXPECT_EQ(exact.bundleIdPattern, "com.studio.pocket");
	EXPECT_FALSE(exact.expired);
	ASSERT_EQ(exact.certificateThumbprints.size(), 2u);
	EXPECT_EQ(exact.certificateThumbprints[0], "A9993E364706816ABA3E25717850C26C9CD0D89D");
	EXPECT_EQ(exact.certificateThumbprints[1], "589C22335A381F122D129225F5C0BA3056ED5811");
	EXPECT_NE(AppleSigning::FormatProfileLabel(exact).find("Studio Pocket Profile"), str::npos);
	EXPECT_NE(AppleSigning::FormatProfileLabel(exact).find("com.studio.pocket"), str::npos);
	EXPECT_NE(AppleSigning::FormatProfileLabel(exact).find("TEAM123456"), str::npos);

	AppleSigning::ProvisioningProfileInfo wildcard;
	wildcard.path = "/profiles/wild.mobileprovision";
	wildcard.name = "Wildcard";
	wildcard.teamId = "TEAM123456";
	wildcard.bundleIdPattern = "com.studio.*";
	wildcard.expirationUnix = exact.expirationUnix + 100000;

	AppleSigning::ProvisioningProfileInfo expiredProfile = exact;
	expiredProfile.path = "/profiles/old.mobileprovision";
	expiredProfile.expired = true;
	expiredProfile.expirationUnix = exact.expirationUnix + 999999;

	EXPECT_GT(AppleSigning::BundleIdMatchScore("com.studio.pocket", "com.studio.pocket"),
			  AppleSigning::BundleIdMatchScore("com.studio.pocket", "com.studio.*"));
	EXPECT_GT(AppleSigning::BundleIdMatchScore("com.studio.pocket", "com.studio.*"),
			  AppleSigning::BundleIdMatchScore("com.studio.pocket", "*"));
	EXPECT_LT(AppleSigning::BundleIdMatchScore("com.other.app", "com.studio.*"), 0);

	Vector<AppleSigning::ProvisioningProfileInfo> pool{GetMemoryResource(MemTag::Editor)};
	pool.push_back(expiredProfile);
	pool.push_back(wildcard);
	pool.push_back(exact);

	AppleSigning::ProvisioningProfileInfo chosen;
	ASSERT_TRUE(AppleSigning::ChooseMatchingProfile({pool.data(), pool.size()}, "com.studio.pocket", "", chosen));
	EXPECT_EQ(chosen.path, exact.path);
	ASSERT_TRUE(AppleSigning::ChooseMatchingProfile({pool.data(), pool.size()}, "com.studio.other", "TEAM123456", chosen));
	EXPECT_EQ(chosen.path, wildcard.path);
	EXPECT_FALSE(AppleSigning::ChooseMatchingProfile({pool.data(), pool.size()}, "com.studio.pocket", "OTHERTEAM", chosen));

	AppleSigning::SigningIdentity matchedDev;
	ASSERT_TRUE(AppleSigning::ChooseMatchingIdentity({identities.data(), identities.size()}, &exact, true, matchedDev));
	EXPECT_EQ(matchedDev.name, "Apple Development: Studio Dev (DEV1111111)");

	AppleSigning::SigningIdentity matchedDist;
	ASSERT_TRUE(AppleSigning::ChooseMatchingIdentity({identities.data(), identities.size()}, &exact, false, matchedDist));
	EXPECT_EQ(matchedDist.name, "Apple Distribution: Studio Dist (TEAM123456)");
}
