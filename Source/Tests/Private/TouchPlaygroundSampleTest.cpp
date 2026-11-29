#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "TestPlatform.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>

using namespace Shalltear;
namespace fs = std::filesystem;

namespace {

	constexpr f64 FRAME_SECONDS = 1.0 / 60.0;
	constexpr u32 FRAMES = 60;
	constexpr u32 TOUCH = 5;

	fs::path FindSample() {
		std::error_code ec;
		for (fs::path probe = fs::current_path(ec); !probe.empty(); probe = probe.parent_path()) {
			if (fs::exists(probe / "Samples" / "TouchPlayground" / "Project.ini", ec)) {
				return probe / "Samples" / "TouchPlayground";
			}
			if (probe.parent_path() == probe) {
				break;
			}
		}
		return {};
	}

	class TouchPlaygroundSampleFixture : public ::testing::Test {
	protected:
		fs::path _root;
		str _sdkRoot;
		Handle<Window> _window;

		void SetUp() override {
			_sdkRoot = ScriptProjectOps::GetSDKRoot();
			if (_sdkRoot.empty()) {
				GTEST_SKIP() << "no Shalltear CMake package found";
			}
			CppToolchain::DiscoveryOptions discovery;
			discovery.sdkRoot = _sdkRoot;
			if (CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(discovery); !toolchain.IsComplete()) {
				GTEST_SKIP() << "toolchain incomplete:\n"
							 << CppToolchain::Describe(toolchain);
			}
			const fs::path sample = FindSample();
			ASSERT_FALSE(sample.empty());

			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_touch_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
			for (const char* part : {"Assets", "BuildProfiles", "Source", "Android"}) {
				fs::copy(sample / part, _root / part, fs::copy_options::recursive);
			}
			for (const char* file : {"Project.ini", "ProjectSettings.ini", "CMakeLists.txt", "CMakePresets.json"}) {
				fs::copy_file(sample / file, _root / file);
			}
			str settings = FileSystem::ReadTextFile(Path((_root / "ProjectSettings.ini").generic_string()), MemTag::Editor);
			ASSERT_TRUE(FileSystem::WriteTextFile(Path((_root / "ProjectSettings.ini").generic_string()), settings + "\n[Audio]\ndevice = None\n"));

			FileSystem::Mount("engine", Path((sample.parent_path().parent_path() / "EngineAssets").generic_string()));
			FileSystem::Mount("project", Path(_root.generic_string()));
			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			paths.user = Path((_root / "UserSettings.ini").generic_string());
			paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			JobSystem::Initialize();
			LogManager::Initialize({false, false});
			TypeRegistry::InitializePrimitives();
			WindowSystem::Initialize();
			UISystem::Initialize();
			SceneSystem::Initialize();
			ModuleSystem::Initialize();
			for (const char* package : {"Physics3D" SLT_TEST_DLL_SUFFIX, "Audio" SLT_TEST_DLL_SUFFIX, "Network" SLT_TEST_DLL_SUFFIX}) {
				ASSERT_TRUE(ModuleSystem::IsLoaded(ModuleSystem::Load(Path(package), ModuleLoadPolicy::InPlace))) << package;
			}
			AssetDatabase::Initialize();
			AssetDatabase::ScanProjectDirectory();

			ScriptProjectOps::ScaffoldOptions options;
			options.moduleName = "TouchPlayground";
			options.sdkRoot = _sdkRoot;
			options.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
			ScriptProjectOps::ScaffoldResult regenerated;
			ASSERT_TRUE(ScriptProjectOps::RegenerateProjectFiles(_root.generic_string(), options, regenerated));

			CompileService service;
			service.RefreshToolchain();
			CompileRequest request;
			request.projectPath = _root.generic_string();
			request.enabledPackages = {str("dev.shalltear.audio"), str("dev.shalltear.physics3d"), str("dev.shalltear.network")};
			ASSERT_TRUE(service.RequestCompile(request));
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(300);
			while (service.IsBusy() && std::chrono::steady_clock::now() < deadline) {
				service.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			service.PumpMainThread();
			if (service.GetState() != CompileState::Succeeded) {
				str diagnostics;
				for (const CompilerDiagnostic& diagnostic : service.GetDiagnostics()) {
					diagnostics += diagnostic.raw + "\n";
				}
				FAIL() << "the sample's code doesn't compile with this SDK:\n"
					   << diagnostics;
			}
			const str module = ScriptProjectOps::GetModuleBinaryPath(_root.generic_string(), str(ScriptProjectOps::GetActiveConfigName()));
			ASSERT_TRUE(ModuleSystem::IsLoaded(ModuleSystem::Load(Path(module))));

			WindowDesc window;
			window.title = "Touch Playground";
			_window = WindowSystem::Create(window);
			Input::SetGameplayInputRouted(true);
			Input::SetGameplayPointerRouted(true);
		}

		void TearDown() override {
			if (_root.empty()) {
				return;
			}
			SceneSystem::Terminate();
			ModuleSystem::Terminate();
			AssetDatabase::Terminate();
			UISystem::Terminate();
			WindowSystem::Terminate();
			Settings::Terminate();
			LogManager::Terminate();
			JobSystem::Terminate();
			FileSystem::Unmount("project");
			FileSystem::Unmount("engine");
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		static Guid SceneGuid(const char* name) {
			return AssetDatabase::LookupGuid(Path(str("project://Assets/Scenes/") + name + ".scene"));
		}

		static Component* FindComponent(const char* objectName, const char* typeName) {
			Scene* scene = SceneSystem::GetPrimaryScene().Get();
			SceneObject* object = scene ? scene->FindObjectByName(objectName).Get() : nullptr;
			const TypeInfo* type = TypeRegistry::FindType(StringHash(typeName));
			for (u32 i = 0; object && type && i < object->GetComponentCount(); ++i) {
				Component* candidate = object->GetComponentAt(i).Get();
				if (candidate && TypeRegistry::IsDerivedFrom(candidate->GetType(), type)) {
					return candidate;
				}
			}
			return nullptr;
		}

		static UIPanelRenderer* FindPanel(const char* objectName) {
			Scene* scene = SceneSystem::GetPrimaryScene().Get();
			SceneObject* object = scene ? scene->FindObjectByName(objectName).Get() : nullptr;
			return object ? object->GetComponent<UIPanelRenderer>().Get() : nullptr;
		}

		static u32 CountChildren(UIPanelRenderer& panel, std::string_view id) {
			UI::Context* context = panel.GetContext();
			const UI::Element* element = context ? context->GetElement(panel.FindElement(id)) : nullptr;
			u32 count = 0;
			for (u32 index = element ? element->firstChild : UI::INVALID_UI_INDEX; index != UI::INVALID_UI_INDEX;
				 index = context->GetElement(context->MakeHandle(index))->nextSibling) {
				++count;
			}
			return count;
		}

		void RunFrame(FixedTimestep& fixed, u32 frame) {
			WindowSystem::PumpEvents();
			if (_window.IsValid()) {
				const Vec2I at{200 + static_cast<i32>(frame) * 6, 300 + static_cast<i32>(frame) * 3};
				if (frame == TOUCH) {
					TestPlatform::PostTouch(_window, 1, TouchPhase::Began, at);
				} else if (frame > TOUCH && frame < FRAMES - 10) {
					TestPlatform::PostTouch(_window, 1, TouchPhase::Moved, at);
				} else if (frame == FRAMES - 10) {
					TestPlatform::PostTouch(_window, 1, TouchPhase::Ended, at);
				}
			}
			Time::BeginFrame(FRAME_SECONDS);
			SceneSystem::BeginFrame();
			const FrameTime& time = Time::GetFrame();
			fixed.Configure(time.fixedDeltaTime, time.maximumDeltaTime);
			const u32 steps = fixed.Advance(time.ComputeGameDelta());
			FrameStageArgs args;
			for (FrameStage stage : FRAME_STAGES) {
				if (stage == FrameStage::FixedUpdate) {
					for (u32 i = 0; i < steps; ++i) {
						FrameStages::Run(stage, args);
					}
				} else if (stage != FrameStage::Render) {
					FrameStages::Run(stage, args);
				}
			}
			AssetDatabase::CollectGarbage();
		}

		void RunScene(const char* name) {
			FixedTimestep fixed(Time::GetFrame().fixedDeltaTime, Time::GetFrame().maximumDeltaTime);
			SceneSystem::ReplaceScenes(SceneGuid(name));
			for (u32 frame = 0; frame < FRAMES; ++frame) {
				RunFrame(fixed, frame);
			}
		}
	};

} // anonymous namespace

TEST_F(TouchPlaygroundSampleFixture, EachSceneRunsWithPostedTouches) {
	if (!_window.IsValid()) {
		GTEST_SKIP() << "no display in this process (touches need a window)";
	}
	Time::FrameScope clock{FrameTime{}};

	ASSERT_TRUE(SceneSystem::LoadSceneByGuid(SceneGuid("Menu")).IsValid());
	Component* menu = FindComponent("Menu", "PlaygroundMenu");
	ASSERT_NE(menu, nullptr);
	const TypeInfo* menuType = TypeRegistry::FindType(StringHash("PlaygroundMenu"));
	for (const auto& [field, scene] : {std::pair{"paintScene", "Paint"}, std::pair{"tiltScene", "Tilt"}, std::pair{"nameScene", "Name"},
									   std::pair{"statusScene", "Status"}}) {
		const FieldInfo* info = FindField(menuType, StringHash(field));
		ASSERT_NE(info, nullptr) << field;
		SceneAsset* asset = static_cast<Handle<SceneAsset>*>(info->addrFn(menu))->Get();
		ASSERT_NE(asset, nullptr) << field;
		EXPECT_EQ(asset->assetId, SceneGuid(scene)) << field;
	}

	RunScene("Paint");
	ASSERT_EQ(SceneSystem::GetPrimaryScene()->name, "Paint");
	UIPanelRenderer* canvas = FindPanel("Canvas");
	ASSERT_NE(canvas, nullptr);
	EXPECT_GE(CountChildren(*canvas, "canvas"), 10u);

	RunScene("Tilt");
	ASSERT_EQ(SceneSystem::GetPrimaryScene()->name, "Tilt");
	Handle<SceneObject> ball = SceneSystem::GetPrimaryScene()->FindObjectByName("Ball");
	ASSERT_TRUE(ball.IsValid());
	const Vec3 rolled = ball->GetLocalPosition();
	EXPECT_GT(std::abs(rolled.x) + std::abs(rolled.z), 0.05f) << rolled.x << ", " << rolled.z;
	EXPECT_LT(std::abs(rolled.x), 4.0f);
	EXPECT_NEAR(rolled.y, 0.5f, 0.1f);

	RunScene("Name");
	ASSERT_EQ(SceneSystem::GetPrimaryScene()->name, "Name");
	UIPanelRenderer* form = FindPanel("Form");
	ASSERT_NE(form, nullptr);
	EXPECT_GE(CountChildren(*form, "field"), 1u);

	RunScene("Status");
	ASSERT_EQ(SceneSystem::GetPrimaryScene()->name, "Status");
	UIPanelRenderer* status = FindPanel("Status");
	ASSERT_NE(status, nullptr);
	const str frame = status->GetContext()->GetTextString(status->FindElement("frame"));
	EXPECT_TRUE(frame.starts_with("frame: ")) << frame;
	EXPECT_TRUE(status->GetContext()->GetTextString(status->FindElement("network")).starts_with("HTTPS"));
	EXPECT_TRUE(status->GetContext()->GetTextString(status->FindElement("battery")).starts_with("battery: "));

	RunScene("Menu");
	EXPECT_EQ(SceneSystem::GetPrimaryScene()->name, "Menu");
}

#endif
