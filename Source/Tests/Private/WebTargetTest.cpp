#include "TestsPCH.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "CookFamilies.h"
#include "Targets/WebTarget.h"
#include "Web/WebToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	ResolvedProfile WebProfile(std::initializer_list<std::pair<std::string_view, std::string_view>> settings) {
		ResolvedProfile profile;
		profile.name = "Web";
		profile.target = "Web";
		for (const auto& [key, value] : settings) {
			ResolvedSetting setting;
			setting.key = str(key);
			setting.value = str(value);
			setting.rawValue = str(value);
			profile.settings.push_back(std::move(setting));
		}
		return profile;
	}

	bool HasIssue(const Vector<BuildIssue>& issues, std::string_view message) {
		for (const BuildIssue& issue : issues) {
			if (issue.message == message) {
				return true;
			}
		}
		return false;
	}

	class WebTargetTest : public ::testing::Test {
	protected:
		void TearDown() override {
			WebToolchain::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			BuildStepRegistry::Shutdown();
		}
	};

} // anonymous namespace

TEST_F(WebTargetTest, AvailableOnDesktopHosts) {
	const IBuildTarget* target = BuildTargetRegistry::Find("Web");
	ASSERT_NE(target, nullptr);
	EXPECT_EQ(target->GetDisplayName(), "Web");
	str reason;
	const std::string_view host = SLT_TEST_HOST_TARGET;
	if (host == "Windows" || host == "Linux" || host == "MacOS") {
		EXPECT_TRUE(target->IsAvailable(reason));
		EXPECT_TRUE(reason.empty()) << reason;
	} else {
		EXPECT_FALSE(target->IsAvailable(reason));
		EXPECT_EQ(reason, "Web builds need a Windows, Linux, or macOS host");
	}
}

TEST_F(WebTargetTest, ArchivesNeedNoPython) {
	BuildProfileOps::StaticSDKProbe probe;
	BuildProfileOps::FindStaticSDKRoot(probe, WebTarget::Triple);
	if (probe.root.empty()) {
		GTEST_SKIP() << "no static SDK built for Web";
	}
	std::ifstream rules(fs::path(probe.root) / "CMakeFiles" / "rules.ninja");
	if (!rules) {
		GTEST_SKIP() << "the static SDK for Web is packaged (no build rules)";
	}
	u32 archives = 0;
	for (std::string line; std::getline(rules, line);) {
		archives += line.find("llvm-ar") != std::string::npos ? 1u : 0u;
		for (std::string_view wrapper : {"/emar", "\\emar", "/emranlib", "\\emranlib"}) {
			EXPECT_EQ(line.find(wrapper), std::string::npos) << line;
		}
	}
	EXPECT_GT(archives, 0u);
}

TEST_F(WebTargetTest, PackagedLinkTakesEachHostScript) {
	BuildProfileOps::StaticSDKProbe probe;
	BuildProfileOps::FindStaticSDKRoot(probe, WebTarget::Triple);
	if (probe.root.empty()) {
		GTEST_SKIP() << "no static SDK built for Web";
	}
	const fs::path tree(probe.root);
	fs::path installed;
	std::error_code ec;
	for (fs::directory_iterator it(tree / "CMakeFiles" / "Export", ec), end; !ec && it != end; it.increment(ec)) {
		installed = fs::is_regular_file(it->path() / "ShalltearTargets.cmake", ec) ? it->path() / "ShalltearTargets.cmake" : installed;
	}
	if (installed.empty()) {
		GTEST_SKIP() << "the static SDK for Web is packaged (no build rules)";
	}
	const auto occurrences = [](const fs::path& path, std::string_view flag) {
		std::ifstream file(path, std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		u32 found = 0;
		for (size_t at = text.find(flag); at != std::string::npos; at = text.find(flag, at + flag.size())) {
			++found;
		}
		return found;
	};
	for (std::string_view flag : {"--js-library=", "--pre-js="}) {
		EXPECT_EQ(occurrences(tree / "ShalltearTargets.cmake", flag), occurrences(installed, flag)) << flag;
	}
	EXPECT_GT(occurrences(installed, "--js-library="), 0u);
}

TEST_F(WebTargetTest, CookAsksForWGSL) {
	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	EXPECT_EQ(target->GetShaderTarget(), ShaderTarget::WGSL);
	EXPECT_EQ(target->GetTextureFamily(), TextureFamily::Desktop);
	EXPECT_FALSE(target->RequiresMonotonicBuildNumber());

	Vector<BuildStepDesc> steps{GetMemoryResource(MemTag::Editor)};
	BuildStepRegistry::GetSteps(steps, WebTarget::Id);
	i32 cook = -1;
	i32 stage = -1;
	for (size_t index = 0; index < steps.size(); ++index) {
		cook = steps[index].name == "cook-content" ? static_cast<i32>(index) : cook;
		stage = steps[index].name == "web-stage" ? static_cast<i32>(index) : stage;
	}
	ASSERT_GE(cook, 0);
	EXPECT_GT(stage, cook);
}

TEST_F(WebTargetTest, ConfigureLeavesTheCompilerToTheToolchain) {
	const fs::path root = fs::temp_directory_path() /
						  ("shalltear_webtarget_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const auto write = [](const fs::path& path, std::string_view text) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
	};
	write(root / WebToolchain::VersionsInCheckout,
		  R"({"emscripten": {"version": "7.0.1"}, "node": {"version": "24.19.0"}, "python": {"version": "3.13.3"}, "dawn": {"tag": "v1"}})");
	const fs::path tools = root / "External" / "Prebuilt" / "web";
	for (const auto& [folder, version, program] : {std::tuple{"emscripten", "7.0.1", std::string("emscripten/.emscripten")},
												   std::tuple{"node", "24.19.0", std::string(std::string_view(SLT_TEST_HOST_TARGET) == "Windows" ? "node.exe" : "bin/node")},
												   std::tuple{"python", "3.13.3", std::string(std::string_view(SLT_TEST_HOST_TARGET) == "Windows" ? "python.exe" : "bin/python3")},
												   std::tuple{"tint", "v1", std::string("bin/tint") + SLT_TEST_EXE_SUFFIX},
												   std::tuple{"emdawnwebgpu", "v1", std::string("emdawnwebgpu.port.py")}}) {
		write(tools / folder / version / ".fetched", version);
		write(tools / folder / version / program, "");
	}
	WebToolchain::SetCheckout(root.generic_string());

	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	ResolvedProfile profile;
	profile.name = "Page";
	BuildContext context;
	context.profile = &profile;
	context.stagingDir = (root / "Builds" / "Page").generic_string();
	context.intermediateDir = (root / "Library" / "Page").generic_string();
	EXPECT_TRUE(context.useEditorCompiler);
	EXPECT_TRUE(context.defaultCompressionMethod.empty());
	target->ConfigurePipeline(context);
	EXPECT_FALSE(context.useEditorCompiler);
	EXPECT_EQ(context.defaultCompressionMethod, "LZ4HC");
	EXPECT_EQ(context.entrySource, "PlayerMain.cpp");
	ASSERT_EQ(context.defines.size(), 1u);
	EXPECT_EQ(context.defines[0], "SLT_PLAYER");
	ASSERT_EQ(context.configureDefinitions.size(), 2u);
	EXPECT_EQ(context.configureDefinitions[0], "SHALLTEAR_WEB_TOOLS=" + tools.generic_string());
	EXPECT_EQ(context.configureDefinitions[1], "SHALLTEAR_WEB_MAXIMUM_MEMORY=2048");

	const str launch = target->GetLaunchCommand(context);
	EXPECT_NE(launch.find("web_run.py"), str::npos) << launch;
	EXPECT_NE(launch.find(context.stagingDir), str::npos) << launch;
	EXPECT_NE(launch.find(context.intermediateDir + "/web.log"), str::npos) << launch;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST_F(WebTargetTest, DefaultsAskForBothFamilies) {
	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	const ResolvedProfile profile = WebProfile({});
	EXPECT_TRUE(target->UsesTextureFamily(profile, TextureFamily::Desktop));
	EXPECT_TRUE(target->UsesTextureFamily(profile, TextureFamily::Mobile));
	Vector<TextureFamily> families{GetMemoryResource(MemTag::Editor)};
	CookFamilies::Collect(target, &profile, families);
	ASSERT_EQ(families.size(), 2u);
	EXPECT_EQ(CookFamilies::PackageName(families[0], families.size()), "Content.Desktop.slpak");
	EXPECT_EQ(CookFamilies::PackageName(families[1], families.size()), "Content.Mobile.slpak");

	Vector<BuildSettingDesc> settings{GetMemoryResource(MemTag::Editor)};
	target->DescribeSettings(settings);
	ASSERT_EQ(settings.size(), 11u);
	EXPECT_EQ(settings[0].key, "textureFamilies");
	EXPECT_EQ(settings[0].defaultValue, "DesktopAndMobile");
	EXPECT_EQ(settings[3].key, "maximumMemory");
	EXPECT_EQ(settings[3].defaultValue, "2048");
	EXPECT_EQ(settings[5].key, "dataCaching");
	EXPECT_EQ(settings[5].type, BuildSettingType::Bool);
	EXPECT_EQ(settings[5].defaultValue, "true");
	EXPECT_EQ(settings[9].key, "aotCompile");
	EXPECT_EQ(settings[9].defaultValue, "true");
	EXPECT_EQ(settings[10].key, "keepPreviousBuilds");
	EXPECT_EQ(settings[10].defaultValue, "false");
}

TEST_F(WebTargetTest, OneFamilyWritesThePlainName) {
	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	const ResolvedProfile profile = WebProfile({{"textureFamilies", "Mobile"}});
	Vector<TextureFamily> families{GetMemoryResource(MemTag::Editor)};
	CookFamilies::Collect(target, &profile, families);
	ASSERT_EQ(families.size(), 1u);
	EXPECT_EQ(families[0], TextureFamily::Mobile);
	EXPECT_EQ(CookFamilies::PackageName(families[0], families.size()), "Content.slpak");
	CookFamilies::Collect(BuildTargetRegistry::Find("Windows"), &profile, families);
	ASSERT_EQ(families.size(), 1u);
	EXPECT_EQ(families[0], TextureFamily::Desktop);
}

TEST_F(WebTargetTest, OutOfRangeMemoryLimitIsRefused) {
	const IBuildTarget* target = BuildTargetRegistry::Find(WebTarget::Id);
	ASSERT_NE(target, nullptr);
	constexpr std::string_view Message = "Maximum Memory should be 256-4096 MiB.";
	for (const auto& [value, refused] : {std::pair{"255", true}, std::pair{"256", false}, std::pair{"4096", false}, std::pair{"4097", true},
										 std::pair{"2GB", true}}) {
		Vector<BuildIssue> issues{GetMemoryResource(MemTag::Editor)};
		target->Validate("", WebProfile({{"maximumMemory", value}}), issues);
		EXPECT_EQ(HasIssue(issues, Message), refused) << value;
	}
	BuildContext context;
	const ResolvedProfile profile = WebProfile({{"maximumMemory", "512"}});
	context.profile = &profile;
	target->ConfigurePipeline(context);
	bool passed = false;
	for (const str& definition : context.configureDefinitions) {
		passed = passed || definition == "SHALLTEAR_WEB_MAXIMUM_MEMORY=512";
	}
	EXPECT_TRUE(passed);
}

TEST_F(WebTargetTest, FolderPageTemplateReadsIndexHtmlAndReportsFolder) {
	const fs::path root = fs::temp_directory_path() /
						  ("shalltear_webtpl_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const fs::path tplDir = root / "WebTemplate";
	fs::create_directories(tplDir);
	std::ofstream(tplDir / "index.html", std::ios::binary) << "<title>{{SHALLTEAR_TITLE}}</title>";

	str name;
	str folder;
	const str contents = WebTarget::ReadPageTemplate(root.generic_string(), "WebTemplate", name, &folder);
	EXPECT_EQ(contents, "<title>{{SHALLTEAR_TITLE}}</title>");
	EXPECT_EQ(name, "WebTemplate/index.html");
	EXPECT_EQ(fs::weakly_canonical(fs::path(folder)), fs::weakly_canonical(tplDir));

	str fileName;
	str fileFolder;
	const str singleFile = WebTarget::ReadPageTemplate(root.generic_string(), "WebTemplate/index.html", fileName, &fileFolder);
	EXPECT_EQ(singleFile, contents);
	EXPECT_EQ(fileName, "WebTemplate/index.html");
	EXPECT_TRUE(fileFolder.empty());

	std::error_code ec;
	fs::remove_all(root, ec);
}
