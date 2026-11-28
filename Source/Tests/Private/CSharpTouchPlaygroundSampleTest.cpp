#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "CSharpConformance.h"
#include "CSharpRuntimeFixture.h"
#include "Checkout.h"
#include "EditorTestHooks.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Input/InputEvent.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UIPanelRenderer.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include "Shalltear/Editor/EditorConsole.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::CSharpEditor;
using namespace Shalltear::CSharpTests;

namespace {

	namespace fs = std::filesystem;

	constexpr f64 FRAME_SECONDS = 1.0 / 60.0;
	constexpr u32 FRAMES = 60;
	constexpr u32 TOUCH = 5;

	class CSharpTouchPlaygroundFixture : public CSharpRuntimeFixture {
	protected:
		const EditorTestHooks* _editor = nullptr;
		fs::path _root;
		Handle<Window> _window;
		std::optional<CSharpConformance::UIRig> _ui;
		std::array<ModuleHandle, 2> _network{};

		bool LoadPackages() override {
			if (!CSharpConformance::StandUpPackages(nullptr) || !CSharpConformance::StandUpAudio(nullptr)) {
				return false;
			}
			const char* packages[] = {"Network" SLT_TEST_DLL_SUFFIX, "NetworkCSharp" SLT_TEST_DLL_SUFFIX};
			for (size_t index = 0; index < _network.size(); ++index) {
				_network[index] = ModuleSystem::Load(Path(packages[index]), ModuleLoadPolicy::InPlace);
				if (!ModuleSystem::IsLoaded(_network[index])) {
					return false;
				}
			}
			return true;
		}

		void SetUp() override {
			const fs::path sample = Checkout::Find("Samples/TouchPlaygroundCSharp");
			_root = fs::temp_directory_path() / ("shalltear_csharp_touch_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			std::error_code ec;
			fs::create_directories(_root, ec);
			if (!sample.empty()) {
				for (const char* part : {"Assets", "BuildProfiles", "Android"}) {
					fs::copy(sample / part, _root / part, fs::copy_options::recursive, ec);
				}
				for (const char* file : {"Project.ini", "ProjectSettings.ini", "CSharp.props"}) {
					fs::copy_file(sample / file, _root / file, ec);
				}
			}
			const Path settings((_root / "ProjectSettings.ini").generic_string());
			FileSystem::WriteTextFile(settings, FileSystem::ReadTextFile(settings, MemTag::Editor) + "\n[Audio]\ndevice = None\n");
			SettingsPaths paths;
			paths.project = settings;
			paths.user = Path((_root / "UserSettings.ini").generic_string());
			paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			Settings::Initialize(paths);

			CSharpRuntimeFixture::SetUp();
			ASSERT_FALSE(sample.empty());
			const auto get = reinterpret_cast<GetEditorTestHooksFn>(
				ModuleSystem::FindSymbol(ModuleSystem::GetNativeHandle(_package), EDITOR_TEST_HOOKS_SYMBOL));
			ASSERT_NE(get, nullptr);
			_editor = get();
			const fs::path engineAssets = Checkout::Find("EngineAssets");
			ASSERT_FALSE(engineAssets.empty());
			FileSystem::Mount("engine", Path(engineAssets.generic_string()));
			FileSystem::Mount("project", Path(_root.generic_string()));
			EditorConsole::Initialize();
			SceneSystem::Initialize();
			ASSERT_TRUE(Attach()) << _error;
			AssetDatabase::Initialize();
			AssetDatabase::ScanProjectDirectory();

			WindowSystem::Initialize();
			WindowDesc desc;
			desc.title = "TouchPlaygroundCSharp";
			desc.clientSize = {480, 640};
			desc.flags = WindowFlags::Hidden;
			_window = WindowSystem::Create(desc);
			TestPlatform::PostFocus(_window, true);
			WindowSystem::PumpEvents();
			ASSERT_TRUE(WindowSystem::GetFocusedWindow().IsValid());
			Input::SetGameplayInputRouted(true);
			Input::SetGameplayPointerRouted(true);
			_ui.emplace();
			ASSERT_TRUE(_ui->IsReady());

			const str sdk = _hooks->findSDKRoot();
			if (sdk.empty()) {
				GTEST_SKIP() << "pinned .NET SDK not found";
			}
			CSharpProjectFiles::Options files = _editor->getDefaultProjectOptions(_root.generic_string(), sdk);
			files.allowUnsafeCode = true;
			CSharpProjectFiles::Result written;
			ASSERT_TRUE(_editor->writeProjectFiles(files, written));
			CompileOptions options;
			options.projectPath = _root.generic_string();
			options.projectFile = "TouchPlaygroundCSharp.Scripts.csproj";
			options.muxer = (fs::path(sdk) / _editor->muxerName).generic_string();
			options.pinStamp = "touch";
			options.buildServers = false;
			_editor->configureCompile(options);
			ASSERT_TRUE(_editor->requestCompile());
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
			while (_editor->getCompile().IsBusy() && std::chrono::steady_clock::now() < deadline) {
				_editor->pumpCompile();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			str diagnostics;
			for (const CSharpDiagnostics::Diagnostic& diagnostic : _editor->getCompile().GetDiagnostics()) {
				diagnostics += _editor->describeDiagnostic(diagnostic) + "\n";
			}
			ASSERT_EQ(_editor->getCompile().GetState(), CompileState::Succeeded) << diagnostics << _log.Delivered().Joined();
			_editor->beginReload(_editor->getCompileOutput());
			_editor->requestReload();
			_editor->pumpReload();
			ASSERT_EQ(_editor->getReloadOutcome(), CSharpReload::Outcome::Loaded) << _log.Delivered().Joined();
		}

		void TearDown() override {
			if (_editor) {
				_editor->shutdownReload();
			}
			SceneSystem::Terminate();
			while (AssetDatabase::CollectGarbage() > 0) {
			}
			_ui.reset();
			_window = {};
			WindowSystem::Terminate();
			AssetDatabase::Terminate();
			EditorConsole::Terminate();
			CSharpRuntimeFixture::TearDown();
			Settings::Terminate();
			FileSystem::Unmount("project");
			FileSystem::Unmount("engine");
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		static Guid SceneGuid(const char* name) { return AssetDatabase::LookupGuid(Path(str("project://Assets/Scenes/") + name + ".scene")); }

		static str PrimaryName() {
			Scene* scene = SceneSystem::GetPrimaryScene().Get();
			return scene ? scene->name : str();
		}

		static UIPanelRenderer* Panel(const char* objectName) {
			Scene* scene = SceneSystem::GetPrimaryScene().Get();
			Handle<SceneObject> object = scene ? scene->FindObjectByName(objectName) : Handle<SceneObject>();
			UIPanelRenderer* panel = object.IsValid() ? object->GetComponent<UIPanelRenderer>().Get() : nullptr;
			return panel && panel->GetContext() ? panel : nullptr;
		}

		static str Text(UIPanelRenderer& panel, std::string_view id) { return panel.GetContext()->GetTextString(panel.FindElement(id)); }

		static u32 CountChildren(UIPanelRenderer& panel, std::string_view id) {
			UI::Context* context = panel.GetContext();
			const UI::Element* element = context->GetElement(panel.FindElement(id));
			u32 count = 0;
			for (u32 index = element ? element->firstChild : UI::INVALID_UI_INDEX; index != UI::INVALID_UI_INDEX;
				 index = context->GetElement(context->MakeHandle(index))->nextSibling) {
				++count;
			}
			return count;
		}

		static void Click(UIPanelRenderer& panel, std::string_view id) {
			UI::Context* context = panel.GetContext();
			context->Update();
			const UI::Rect rect = context->GetLayout(panel.FindElement(id)).borderBox;
			const Vec2I point{static_cast<i32>(rect.x + rect.w * 0.5f), static_cast<i32>(rect.y + rect.h * 0.5f)};
			for (const InputEventType type : {InputEventType::MouseMove, InputEventType::MouseDown, InputEventType::MouseUp}) {
				InputEvent event{};
				event.type = type;
				event.button = MouseButton::Left;
				event.mousePosPx = point;
				context->InjectInput(event);
			}
			context->Update();
		}

		void RunFrame(FixedTimestep& fixed, u32 frame, bool touches) {
			WindowSystem::PumpEvents();
			if (touches) {
				const Vec2I at{100 + static_cast<i32>(frame) * 4, 300 + static_cast<i32>(frame) * 2};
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

		void RunFrames(FixedTimestep& fixed, bool touches) {
			for (u32 frame = 0; frame < FRAMES; ++frame) {
				RunFrame(fixed, frame, touches);
			}
		}

		void OpenFromMenu(FixedTimestep& fixed, const char* button, const char* scene) {
			ASSERT_EQ(PrimaryName(), "Menu") << _log.Delivered().Joined();
			UIPanelRenderer* menu = Panel("Menu");
			ASSERT_NE(menu, nullptr);
			Click(*menu, button);
			RunFrame(fixed, 0, false);
			ASSERT_EQ(PrimaryName(), scene) << _log.Delivered().Joined();
		}

		void BackToMenu(FixedTimestep& fixed) {
			TestPlatform::PostKey(_window, Key::Escape, true);
			RunFrame(fixed, 0, false);
			TestPlatform::PostKey(_window, Key::Escape, false);
			RunFrame(fixed, 0, false);
			ASSERT_EQ(PrimaryName(), "Menu") << _log.Delivered().Joined();
		}
	};

} // anonymous namespace

TEST_F(CSharpTouchPlaygroundFixture, EachSceneRunsFromTheMenu) {
	Time::FrameScope clock{FrameTime{}};
	FixedTimestep fixed(Time::GetFrame().fixedDeltaTime, Time::GetFrame().maximumDeltaTime);

	ASSERT_TRUE(SceneSystem::LoadSceneByGuid(SceneGuid("Menu")).IsValid());
	RunFrame(fixed, 0, false);

	OpenFromMenu(fixed, "paint", "Paint");
	RunFrames(fixed, true);
	UIPanelRenderer* canvas = Panel("Canvas");
	ASSERT_NE(canvas, nullptr);
	EXPECT_GE(CountChildren(*canvas, "canvas"), 10u);
	BackToMenu(fixed);

	OpenFromMenu(fixed, "tilt", "Tilt");
	RunFrames(fixed, true);
	Handle<SceneObject> ball = SceneSystem::GetPrimaryScene()->FindObjectByName("Ball");
	ASSERT_TRUE(ball.IsValid());
	const Vec3 rolled = ball->GetLocalPosition();
	EXPECT_GT(std::abs(rolled.x) + std::abs(rolled.z), 0.05f) << rolled.x << ", " << rolled.z;
	EXPECT_LT(std::abs(rolled.x), 4.0f);
	EXPECT_NEAR(rolled.y, 0.5f, 0.1f);
	BackToMenu(fixed);

	OpenFromMenu(fixed, "name", "Name");
	RunFrames(fixed, false);
	UIPanelRenderer* form = Panel("Form");
	ASSERT_NE(form, nullptr);
	EXPECT_GE(CountChildren(*form, "field"), 1u);
	BackToMenu(fixed);

	OpenFromMenu(fixed, "status", "Status");
	RunFrames(fixed, false);
	UIPanelRenderer* status = Panel("Status");
	ASSERT_NE(status, nullptr);
	EXPECT_TRUE(Text(*status, "frame").starts_with("frame: ")) << Text(*status, "frame");
	EXPECT_TRUE(Text(*status, "network").starts_with("HTTPS")) << Text(*status, "network");
	EXPECT_EQ(Text(*status, "battery"), "battery: read on a phone");
	EXPECT_TRUE(Text(*status, "device").starts_with("GPU: ")) << Text(*status, "device");
	BackToMenu(fixed);
	EXPECT_EQ(_log.Delivered().CountAtLeast(LogLevel::Error), 0u) << _log.Delivered().Joined();
}

#endif
