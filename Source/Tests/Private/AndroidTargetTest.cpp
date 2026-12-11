#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "AndroidFakeTools.h"
#include "BuildIssueActions.h"
#include "ScopedSettingsStore.h"
#include "TestPlatform.h"
#include "Android/AndroidKeyFlow.h"
#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"
#include "Android/AndroidToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	class AndroidTargetTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_androidtarget_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1))) /
					"Game";
			fs::create_directories(_root / "Assets");
			std::ofstream(_root / "Project.ini") << "[Project]\nname = Pocket Game\n";
		}

		void TearDown() override {
			AndroidTools::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			BuildStepRegistry::Shutdown();
			std::error_code ec;
			fs::remove_all(_root.parent_path(), ec);
		}

		str Root() const { return _root.generic_string(); }

		ResolvedProfile Resolve(std::initializer_list<std::pair<const char*, const char*>> settings) const {
			BuildProfile profile;
			profile.name = "Phone";
			profile.target = str(AndroidTarget::Id);
			for (const auto& [key, value] : settings) {
				profile.SetString(key, value);
			}
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(Root(), "Phone"), profile));
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildTargetRegistry::GetSchemaFor(AndroidTarget::Id, schema);
			ResolvedProfile resolved;
			BuildProfileOps::ResolveProfile(Root(), "Phone", schema, resolved);
			return resolved;
		}

		static Vector<BuildIssue> Validate(const str& root, const ResolvedProfile& profile) {
			Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
			const IBuildTarget* target = BuildTargetRegistry::Find(AndroidTarget::Id);
			EXPECT_NE(target, nullptr);
			if (target) {
				target->Validate(root, profile, issues);
			}
			return issues;
		}

		static const BuildIssue* IssueFor(const Vector<BuildIssue>& issues, std::string_view key, std::string_view text) {
			for (const BuildIssue& issue : issues) {
				if (issue.key == key && issue.message.find(text) != str::npos) {
					return &issue;
				}
			}
			return nullptr;
		}
	};

} // anonymous namespace

TEST_F(AndroidTargetTest, SchemaRoundTripsThroughAProfile) {
	const ResolvedProfile resolved = Resolve({{"packageName", "dev.pocket.game"},
											  {"architecture", "x86_64"},
											  {"packageFormat", "AAB"},
											  {"minimumAPILevel", "34"},
											  {"orientation", "Portrait"},
											  {"buildSystem", "Direct"}});
	auto value = [&resolved](const char* key) {
		const ResolvedSetting* setting = resolved.Find(key);
		return setting ? setting->value : str("<missing>");
	};
	EXPECT_EQ(value("packageName"), "dev.pocket.game");
	EXPECT_EQ(value("architecture"), "x86_64");
	EXPECT_EQ(value("packageFormat"), "AAB");
	EXPECT_EQ(value("minimumAPILevel"), "34");
	EXPECT_EQ(value("orientation"), "Portrait");
	EXPECT_EQ(value("resizableActivity"), "true");
	EXPECT_EQ(value("splitContent"), "false");
	const ResolvedSetting* allowed = resolved.Find("allowedOrientations");
	ASSERT_NE(allowed, nullptr);
	ASSERT_EQ(allowed->items.size(), 2u);
	EXPECT_EQ(allowed->items[0], "LandscapeLeft");

	BuildProfile loaded;
	ASSERT_TRUE(BuildProfileOps::LoadProfile(BuildProfileOps::GetProfilePath(Root(), "Phone"), loaded));
	EXPECT_EQ(loaded.target, "Android");
	EXPECT_EQ(loaded.GetString("packageFormat"), "AAB");

	const IBuildTarget* target = BuildTargetRegistry::Find("Android");
	ASSERT_NE(target, nullptr);
	EXPECT_EQ(target->GetTextureFamily(), TextureFamily::Mobile);
	EXPECT_TRUE(target->RequiresMonotonicBuildNumber());
}

TEST_F(AndroidTargetTest, PackageNameRules) {
	struct Row {
		const char* name;
		bool valid;
	};
	const Row rows[] = {
		{"com.company.game", true},
		{"dev.pocket.game_2", true},
		{"a.b", true},
		{"io.Shalltear.Demo", true},
		{"game", false},
		{"", false},
		{"com..game", false},
		{".com.game", false},
		{"com.game.", false},
		{"com.2game", false},
		{"com.my-game", false},
		{"com.game.$", false},
	};
	for (const Row& row : rows) {
		EXPECT_EQ(AndroidTarget::IsValidPackageName(row.name), row.valid) << row.name;
	}
	const ResolvedProfile invalid = Resolve({{"packageName", "com.my-game"}, {"configuration", "Debug"}});
	EXPECT_NE(IssueFor(Validate(Root(), invalid), "packageName", "isn't a valid package name"), nullptr);
	EXPECT_EQ(AndroidTarget::ResolvePackageName(Root(), Resolve({})), "com.example.pocketgame");
}

TEST_F(AndroidTargetTest, LiteralPasswordIsRefused) {
	const ResolvedProfile literal = Resolve({{"keystorePassword", "hunter2"}, {"keyPassword", "${ENV:SLT_KEY_PASSWORD}"}});
	const Vector<BuildIssue> issues = Validate(Root(), literal);
	const BuildIssue* refused = IssueFor(issues, "keystorePassword", "must be ${ENV:NAME}");
	ASSERT_NE(refused, nullptr);
	EXPECT_EQ(refused->severity, BuildIssueSeverity::Error);
	EXPECT_EQ(IssueFor(issues, "keyPassword", "must be"), nullptr);
}

TEST_F(AndroidTargetTest, VersionCodeMustGrow) {
	ASSERT_TRUE(BuildProfileOps::RecordVersionCode(Root(), "dev.pocket.game", 41));
	EXPECT_EQ(BuildProfileOps::GetLastVersionCode(Root(), "dev.pocket.game"), 41u);
	EXPECT_EQ(BuildProfileOps::GetLastVersionCode(Root(), "dev.other.game"), 0u);

	const ResolvedProfile same = Resolve({{"packageName", "dev.pocket.game"}, {"buildNumber", "41"}});
	EXPECT_NE(IssueFor(Validate(Root(), same), "buildNumber", "version code 41 isn't above 41 (last build of dev.pocket.game)"), nullptr);
	const ResolvedProfile raised = Resolve({{"packageName", "dev.pocket.game"}, {"buildNumber", "42"}});
	EXPECT_EQ(IssueFor(Validate(Root(), raised), "buildNumber", "version code"), nullptr);
}

TEST_F(AndroidTargetTest, ExampleNameIsRefusedInRelease) {
	const ResolvedProfile release = Resolve({{"configuration", "Release"}});
	EXPECT_NE(IssueFor(Validate(Root(), release), "packageName", "starts with com.example"), nullptr);
	const ResolvedProfile debug = Resolve({{"configuration", "Debug"}});
	EXPECT_EQ(IssueFor(Validate(Root(), debug), "packageName", "starts with com.example"), nullptr);
	const ResolvedProfile bundle = Resolve({{"configuration", "Release"}, {"packageFormat", "AAB"}, {"packageName", "dev.pocket.game"}});
	EXPECT_NE(IssueFor(Validate(Root(), bundle), "keystore", "can't use the debug key"), nullptr);
}

TEST_F(AndroidTargetTest, TripleIsTheAndroidTreesTarget) {
	const AndroidFakeTools::ScopedToolEnvironment environment;
	const fs::path checkout = _root.parent_path() / "Checkout";
	AndroidFakeTools::Touch(checkout / "CMake" / "Toolchains" / "AndroidVersions.json", AndroidFakeTools::VersionsJSON("1.0"));
	AndroidTools::SetCheckout(checkout.generic_string());
	EXPECT_EQ(AndroidTarget::TripleFor("arm64-v8a"), "aarch64-unknown-linux-android33");
	EXPECT_EQ(AndroidTarget::TripleFor("x86_64"), "x86_64-unknown-linux-android33");
}

TEST_F(AndroidTargetTest, BuildsRunOnADevice) {
	const IBuildTarget* android = BuildTargetRegistry::Find(AndroidTarget::Id);
	ASSERT_NE(android, nullptr);
	const std::string_view host = SLT_TEST_HOST_TARGET;
	const bool supportedHost = host == "Windows" || host == "Linux" || host == "MacOS";
	str reason;
	EXPECT_EQ(android->IsAvailable(reason), supportedHost) << reason;
	const IBuildDeviceRunner* runner = android->GetDeviceRunner();
	ASSERT_NE(runner, nullptr);
	EXPECT_FALSE(runner->IsRunning());
	for (const std::string_view id : {"Windows", "Linux"}) {
		const IBuildTarget* desktop = BuildTargetRegistry::Find(id);
		ASSERT_NE(desktop, nullptr);
		EXPECT_EQ(desktop->GetDeviceRunner(), nullptr);
	}
}

TEST_F(AndroidTargetTest, ReleaseApkWarnsAndOffersAKey) {
	const ResolvedProfile apk = Resolve({{"configuration", "Release"}, {"packageName", "dev.pocket.game"}});
	const Vector<BuildIssue> apkIssues = Validate(Root(), apk);
	const BuildIssue* debugKey = IssueFor(apkIssues, "keystore", "can't go to a store");
	ASSERT_NE(debugKey, nullptr);
	EXPECT_EQ(debugKey->severity, BuildIssueSeverity::Warning);
	EXPECT_EQ(debugKey->action, AndroidKeyFlow::CreateKeystoreAction);
	const BuildIssue* format = IssueFor(apkIssues, "packageFormat", "a bundle for a new game");
	ASSERT_NE(format, nullptr);
	EXPECT_EQ(format->severity, BuildIssueSeverity::Warning);

	const ResolvedProfile bundle = Resolve({{"configuration", "Release"}, {"packageFormat", "AAB"}, {"packageName", "dev.pocket.game"}});
	const Vector<BuildIssue> bundleIssues = Validate(Root(), bundle);
	const BuildIssue* refused = IssueFor(bundleIssues, "keystore", "can't use the debug key");
	ASSERT_NE(refused, nullptr);
	EXPECT_EQ(refused->severity, BuildIssueSeverity::Error);
	EXPECT_EQ(refused->action, AndroidKeyFlow::CreateKeystoreAction);
	EXPECT_EQ(IssueFor(bundleIssues, "packageFormat", "a bundle for a new game"), nullptr);
	const BuildIssueActions::Action* create = BuildIssueActions::Find(AndroidKeyFlow::CreateKeystoreAction);
	ASSERT_NE(create, nullptr);
	EXPECT_EQ(create->label, "Create Keystore");
}

TEST_F(AndroidTargetTest, MissingPasswordIsAskedInTheEditor) {
	std::ofstream(_root / "release.p12") << "unreadable store";
	const ResolvedProfile profile = Resolve({{"keystore", "release.p12"}, {"keyAlias", "upload"}});
	const Vector<BuildIssue> asked = Validate(Root(), profile);
	const BuildIssue* missing = IssueFor(asked, "keystorePassword", "needs its password");
	ASSERT_NE(missing, nullptr);
	EXPECT_EQ(missing->action, AndroidKeyFlow::EnterPasswordAction);
	const BuildIssueActions::Action* enter = BuildIssueActions::Find(AndroidKeyFlow::EnterPasswordAction);
	ASSERT_NE(enter, nullptr);
	EXPECT_EQ(enter->label, "Enter Password");
	EXPECT_EQ(IssueFor(asked, "keyAlias", ""), nullptr);

	AndroidSigning::RememberPasswords((_root / "release.p12").generic_string(), "upload", "pw-held-2Qx", {});
	const Vector<BuildIssue> remembered = Validate(Root(), profile);
	AndroidToolchain::SetBatchMode(true, false);
	const Vector<BuildIssue> batch = Validate(Root(), profile);
	AndroidToolchain::SetBatchMode(false, false);
	AndroidSigning::ForgetAllPasswords();
	EXPECT_EQ(IssueFor(remembered, "keystorePassword", ""), nullptr);
	const BuildIssue* refused = IssueFor(batch, "keystorePassword", "set to ${ENV:NAME} in a batch build");
	ASSERT_NE(refused, nullptr);
	EXPECT_TRUE(refused->action.empty());
}

TEST_F(AndroidTargetTest, MissingAliasIsReported) {
	std::string store;
	auto put = [&store](u64 value, u32 width) {
		for (u32 index = width; index > 0; --index) {
			store.push_back(static_cast<char>(value >> (8 * (index - 1))));
		}
	};
	put(0xFEEDFEED, 4);
	put(2, 4);
	put(1, 4);
	put(1, 4);
	put(6, 2);
	store += "legacy";
	put(0, 8);
	put(1, 4);
	store += "k";
	put(0, 4);
	store.append(20, '\0');
	std::ofstream(_root / "old.jks", std::ios::binary) << store;

	const ResolvedProfile wrong = Resolve({{"keystore", "old.jks"}, {"keyAlias", "upload"}, {"keystorePassword", "${ENV:SLT_TEST_STORE}"}});
	const Vector<BuildIssue> issues = Validate(Root(), wrong);
	EXPECT_NE(IssueFor(issues, "keyAlias", "keystore 'old.jks' has no key 'upload' (it has legacy)."), nullptr);
	const ResolvedProfile right = Resolve({{"keystore", "old.jks"}, {"keyAlias", "LEGACY"}, {"keystorePassword", "${ENV:SLT_TEST_STORE}"}});
	EXPECT_EQ(IssueFor(Validate(Root(), right), "keyAlias", ""), nullptr);
	const ResolvedProfile none = Resolve({{"keystore", "old.jks"}, {"keystorePassword", "${ENV:SLT_TEST_STORE}"}});
	EXPECT_NE(IssueFor(Validate(Root(), none), "keyAlias", "needs keyAlias"), nullptr);
}

TEST_F(AndroidTargetTest, SplitContentNeedsABundle) {
	const ResolvedProfile apk = Resolve({{"splitContent", "true"}});
	EXPECT_NE(IssueFor(Validate(Root(), apk), "splitContent", "Split Content needs a bundle. Set packageFormat to AAB."), nullptr);
	const ResolvedProfile bundle = Resolve({{"splitContent", "true"}, {"packageFormat", "AAB"}});
	EXPECT_EQ(IssueFor(Validate(Root(), bundle), "splitContent", ""), nullptr);
}

TEST_F(AndroidTargetTest, MissingToolIsIssueNotFailure) {
	const AndroidFakeTools::ScopedToolEnvironment environment;
	const ScopedUserDataDirectory userData(_root.parent_path() / "UserData");
	const fs::path checkout = _root.parent_path() / "Checkout";
	AndroidFakeTools::Touch(checkout / "CMake" / "Toolchains" / "AndroidVersions.json", AndroidFakeTools::VersionsJSON("1.0"));
	AndroidTools::SetCheckout(checkout.generic_string());
	const AndroidTools tools = AndroidTools::Locate();
	EXPECT_EQ(tools.minAPI, 33);
	EXPECT_EQ(tools.targetAPI, 36);
	ASSERT_EQ(tools.missing.size(), 4u);
	EXPECT_EQ(tools.missing[0], "JDK 1.0");

	const ResolvedProfile profile = Resolve({{"packageName", "dev.pocket.game"}, {"minimumAPILevel", "29"}});
	const Vector<BuildIssue> issues = Validate(Root(), profile);
	const BuildIssue* missing = IssueFor(issues, "", "Android tools are missing: JDK 1.0, NDK 1.0, build-tools 1.0, platform 36r1.");
	ASSERT_NE(missing, nullptr);
	EXPECT_NE(missing->message.find("Fetch them from this panel."), str::npos);
	EXPECT_EQ(missing->action, AndroidToolchain::FetchToolsAction);
	const BuildIssueActions::Action* action = BuildIssueActions::Find(missing->action);
	ASSERT_NE(action, nullptr);
	EXPECT_EQ(action->label, "Fetch Android Tools");
	EXPECT_TRUE(static_cast<bool>(action->run));
	EXPECT_NE(IssueFor(issues, "minimumAPILevel", "outside 33 to 36"), nullptr);
}

TEST(BuildPipelineTargetTest, PackagePhaseRunsAfterStage) {
	BuildStepRegistry::Register("probe-stage", BuildPhase::Stage, [](BuildContext&) { return BuildStepStatus::Succeeded; });
	BuildStepRegistry::Register("probe-package", BuildPhase::Package, [](BuildContext&) { return BuildStepStatus::Succeeded; });
	BuildStepRegistry::Register("probe-post", BuildPhase::PostBuild, [](BuildContext&) { return BuildStepStatus::Succeeded; });
	Vector<BuildStepDesc> steps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(steps);
	auto at = [&steps](std::string_view name) {
		for (size_t index = 0; index < steps.size(); ++index) {
			if (steps[index].name == name) {
				return index;
			}
		}
		return steps.size();
	};
	EXPECT_LT(at("probe-stage"), at("probe-package"));
	EXPECT_LT(at("probe-package"), at("probe-post"));
	EXPECT_LT(at("stage-runtime"), at("probe-package"));
	EXPECT_LT(at("probe-package"), at("post-build-command"));
	BuildStepRegistry::Shutdown();
}

TEST(BuildPipelineTargetTest, TargetStepRunsForItsTargetOnly) {
	BuildStepRegistry::Register("probe-android", BuildPhase::Validate, [](BuildContext&) { return BuildStepStatus::Succeeded; }, nullptr, "Android");
	Vector<BuildStepDesc> each{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(each);
	Vector<BuildStepDesc> android{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(android, "Android");
	Vector<BuildStepDesc> onLinux{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(onLinux, "Linux");
	auto has = [](const Vector<BuildStepDesc>& steps, std::string_view name) {
		for (const BuildStepDesc& step : steps) {
			if (step.name == name) {
				return true;
			}
		}
		return false;
	};
	EXPECT_FALSE(has(each, "probe-android"));
	EXPECT_TRUE(has(android, "probe-android"));
	EXPECT_FALSE(has(onLinux, "probe-android"));
	for (const char* name : {"android-validate", "android-manifest", "android-stage", "android-scripts", "android-package", "android-verify"}) {
		EXPECT_TRUE(has(android, name)) << name;
		EXPECT_FALSE(has(onLinux, name)) << name;
	}
	EXPECT_EQ(android.size(), each.size() + 7);

	BuildStepRegistry::Register("probe-android", BuildPhase::Validate, [](BuildContext&) { return BuildStepStatus::Failed; });
	BuildStepRegistry::GetSteps(onLinux, "Linux");
	EXPECT_FALSE(has(onLinux, "probe-android"));
	BuildStepRegistry::Shutdown();
}
