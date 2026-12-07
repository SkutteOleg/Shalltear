#include "TestsPCH.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "Targets/WebTarget.h"
#include "Web/WebSteps.h"
#include "Web/WebToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view PageTemplate = "<title>{{SHALLTEAR_TITLE}}</title>\n{{SHALLTEAR_HEAD}}\n<canvas id=\"canvas\"></canvas>\n{{SHALLTEAR_BOOT}}\n";

	class WebTargetTest : public ::testing::Test {
	protected:
		void TearDown() override {
			WebToolchain::SetCheckout({});
			BuildTargetRegistry::Shutdown();
			BuildStepRegistry::Shutdown();
		}
	};

} // anonymous namespace

TEST_F(WebTargetTest, AvailableOnWindowsAndLinuxHosts) {
	const IBuildTarget* target = BuildTargetRegistry::Find("Web");
	ASSERT_NE(target, nullptr);
	EXPECT_EQ(target->GetDisplayName(), "Web");
	str reason;
	const std::string_view host = SLT_TEST_HOST_TARGET;
	if (host == "Windows" || host == "Linux") {
		EXPECT_TRUE(target->IsAvailable(reason));
		EXPECT_TRUE(reason.empty()) << reason;
	} else {
		EXPECT_FALSE(target->IsAvailable(reason));
		EXPECT_EQ(reason, "Web builds need a Windows or Linux host");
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
												   std::tuple{"python", "3.13.3", std::string("python.exe")},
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
	target->ConfigurePipeline(context);
	EXPECT_FALSE(context.useEditorCompiler);
	EXPECT_EQ(context.entrySource, "PlayerMain.cpp");
	ASSERT_EQ(context.defines.size(), 1u);
	EXPECT_EQ(context.defines[0], "SLT_PLAYER");
	ASSERT_EQ(context.configureDefinitions.size(), 1u);
	EXPECT_EQ(context.configureDefinitions[0], "SHALLTEAR_WEB_TOOLS=" + tools.generic_string());

	const str launch = target->GetLaunchCommand(context);
	EXPECT_NE(launch.find("web_run.py"), str::npos) << launch;
	EXPECT_NE(launch.find(context.stagingDir), str::npos) << launch;
	EXPECT_NE(launch.find(context.intermediateDir + "/web.log"), str::npos) << launch;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(WebStepsTest, PageFillsItsMarks) {
	str page;
	str error;
	ASSERT_TRUE(WebSteps::FillPage(PageTemplate, "Coins & <Gems>", "Coin Game#2", page, error)) << error;
	EXPECT_EQ(page, "<title>Coins &amp; &lt;Gems&gt;</title>\n\n<canvas id=\"canvas\"></canvas>\n"
					"<script src=\"ShalltearStart.js\" data-module=\"Coin%20Game%232.js\"></script>\n");
}

TEST(WebStepsTest, MissingMarkIsNamed) {
	str page;
	str error;
	EXPECT_FALSE(WebSteps::FillPage("<title>{{SHALLTEAR_TITLE}}</title>{{SHALLTEAR_HEAD}}", "Game", "Game", page, error));
	EXPECT_EQ(error, "the page template has no {{SHALLTEAR_BOOT}} mark");
	EXPECT_TRUE(page.empty());
}
