#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "CSharpConformance.h"
#include "CSharpRuntimeFixture.h"
#include "Checkout.h"
#include "EditorTestHooks.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include "Shalltear/Editor/EditorConsole.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::CSharpEditor;
using namespace Shalltear::CSharpTests;

namespace {

	namespace fs = std::filesystem;

	constexpr f64 FRAME_SECONDS = 1.0 / 60.0;

	class CSharpTerrainIslandFixture : public CSharpRuntimeFixture {
	protected:
		const EditorTestHooks* _editor = nullptr;
		fs::path _root;
		bool _jobs = false;

		bool LoadPackages() override { return CSharpConformance::StandUpPackages(nullptr); }

		void SetUp() override {
			const fs::path sample = Checkout::Find("Samples/TerrainIslandCSharp");
			_root = fs::temp_directory_path() / ("shalltear_csharp_island_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			std::error_code ec;
			fs::create_directories(_root, ec);
			if (!sample.empty()) {
				for (const char* part : {"Assets", "BuildProfiles"}) {
					fs::copy(sample / part, _root / part, fs::copy_options::recursive, ec);
				}
				for (const char* file : {"Project.ini", "ProjectSettings.ini", "CSharp.props"}) {
					fs::copy_file(sample / file, _root / file, ec);
				}
			}
			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			paths.user = Path((_root / "UserSettings.ini").generic_string());
			paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			if (JobSystem::GetWorkerCount() == 0) {
				JobSystem::Initialize();
				_jobs = true;
			}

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

			const str sdk = _hooks->findSDKRoot();
			if (sdk.empty()) {
				GTEST_SKIP() << "pinned .NET SDK not found";
			}
			CSharpProjectFiles::Result written;
			ASSERT_TRUE(_editor->writeProjectFiles(_editor->getDefaultProjectOptions(_root.generic_string(), sdk), written));
			CompileOptions options;
			options.projectPath = _root.generic_string();
			options.projectFile = "TerrainIslandCSharp.Scripts.csproj";
			options.muxer = (fs::path(sdk) / _editor->muxerName).generic_string();
			options.pinStamp = "island";
			options.buildServers = false;
			_editor->configureCompile(options);
			ASSERT_TRUE(_editor->requestCompile());
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
			while (_editor->getCompile().IsBusy() && std::chrono::steady_clock::now() < deadline) {
				_editor->pumpCompile();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			ASSERT_EQ(_editor->getCompile().GetState(), CompileState::Succeeded) << _log.Delivered().Joined();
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
			AssetDatabase::Terminate();
			EditorConsole::Terminate();
			CSharpRuntimeFixture::TearDown();
			Settings::Terminate();
			FileSystem::Unmount("project");
			FileSystem::Unmount("engine");
			if (_jobs) {
				JobSystem::Terminate();
			}
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		void RunFrame(FixedTimestep& fixed) {
			Time::BeginFrame(FRAME_SECONDS);
			SceneSystem::BeginFrame();
			const FrameTime& frame = Time::GetFrame();
			fixed.Configure(frame.fixedDeltaTime, frame.maximumDeltaTime);
			const u32 steps = fixed.Advance(frame.ComputeGameDelta());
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

		bool RestsWithin(FixedTimestep& fixed, SceneObject& player, f32 low, f32 high, f64 limit) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(limit);
			f32 previous = player.GetWorldPosition().y;
			u32 still = 0;
			while (std::chrono::steady_clock::now() < deadline) {
				for (u32 frame = 0; frame < 15; ++frame) {
					RunFrame(fixed);
				}
				const f32 now = player.GetWorldPosition().y;
				still = std::abs(now - previous) < 0.01f ? still + 1 : 0;
				previous = now;
				if (still >= 4) {
					return now >= low && now <= high;
				}
			}
			return false;
		}
	};

} // anonymous namespace

TEST_F(CSharpTerrainIslandFixture, ScriptWalksIntoTheCave) {
	Time::FrameScope clock{FrameTime{}};
	FixedTimestep fixed(Time::GetFrame().fixedDeltaTime, Time::GetFrame().maximumDeltaTime);
	ASSERT_TRUE(SceneSystem::LoadSceneByGuid(AssetDatabase::LookupGuid(Path("project://Assets/Scenes/Island.scene"))).IsValid());
	Scene* island = SceneSystem::GetPrimaryScene().Get();
	ASSERT_NE(island, nullptr);
	Handle<SceneObject> player = island->FindObjectByName("Player");
	Handle<SceneObject> cave = island->FindObjectByName("Cave");
	ASSERT_TRUE(player.IsValid() && cave.IsValid());
	const TypeInfo* walker = TypeRegistry::FindType(StringHash("IslandPlayer"));
	ASSERT_NE(walker, nullptr);

	const f32 start = player->GetWorldPosition().y;
	EXPECT_TRUE(RestsWithin(fixed, *player, start - 0.6f, start + 0.1f, 30.0)) << player->GetWorldPosition().y << " from " << start;
	const Vec3 hole = cave->GetWorldPosition();
	player->SetWorldPosition(hole + Vec3(0.0f, 0.5f, 0.0f));
	EXPECT_TRUE(RestsWithin(fixed, *player, hole.y - 12.5f, hole.y - 11.0f, 30.0)) << player->GetWorldPosition().y << " under " << hole.y;
}

#endif
