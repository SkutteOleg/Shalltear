#pragma once

#include "TestsPCH.h"

#include "UITestUtil.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"

#include "Shalltear/Editor/EditorExtensions.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/PanelManager.h"
#include "Shalltear/Editor/PropertyDrawers.h"
#include "Shalltear/Editor/SceneAnnotations.h"
#include "Shalltear/Editor/SceneAssetDrops.h"
#include "Shalltear/Editor/SceneViewTools.h"
#include "Shalltear/Editor/UndoSystem.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>

namespace TerrainEditorTest {

	using namespace Shalltear;

	inline std::filesystem::path RepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			const std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			const std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	class TerrainEditorFixture : public ::testing::Test {
	protected:
		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / ("shalltear_terrain_editor_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			FileSystem::Mount("project", Path(_root.generic_string()));
			const std::filesystem::path engineAssets = RepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
			}
			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			AssetDatabase::Initialize();
			RegisterBuiltInPanels();
			SceneSystem::Initialize();
			EditorSceneOps::Initialize();
			EditorSelection::Initialize();
			UndoSystem::Initialize();
			SceneAnnotations::Initialize();
			PanelManager::Initialize();
			PropertyDrawers::Initialize();
			EditorPreviews::Initialize();
			_jobs = JobSystem::GetWorkerCount() == 0;
			if (_jobs) {
				JobSystem::Initialize();
			}
			ModuleSystem::Initialize();
			_module = ModuleSystem::Load(Path("Terrain" SLT_TEST_DLL_SUFFIX));
			if (ModuleSystem::IsLoaded(_module)) {
				_base = ModuleSystem::GetNativeHandle(_module);
				EditorExtensions::Load(_base);
			}
			_scene = SceneSystem::CreateScene("Terrain Fixture");
		}

		void TearDown() override {
			UndoSystem::Terminate();
			if (_base) {
				EditorExtensions::Unload(_base);
			}
			SceneViewTools::Terminate();
			SceneSystem::Terminate();
			AssetDatabase::CollectGarbage();
			AssetDatabase::Terminate();
			if (_jobs) {
				JobSystem::Terminate();
			}
			ModuleSystem::Terminate();
			EditorPreviews::Terminate();
			PropertyDrawers::Terminate();
			PanelManager::Terminate();
			SceneAnnotations::Terminate();
			EditorSelection::Terminate();
			EditorSceneOps::Terminate();
			SceneAssetDrops::Terminate();
			Settings::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		bool Loaded() const { return _base != nullptr; }

		Handle<SceneObject> CreateFromMenu() {
			Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
			EditorSceneOps::BuildCreateMenu(_scene, {}, items);
			for (const UI::Widgets::MenuItem& group : items) {
				if (group.label != "3D Object") {
					continue;
				}
				for (const UI::Widgets::MenuItem& item : group.children) {
					if (item.label == "Terrain" && item.onSelect) {
						item.onSelect();
						return Handle<SceneObject>(static_cast<SceneObject*>(EditorSelection::GetActive().Get()));
					}
				}
			}
			return {};
		}

		std::filesystem::path Physical(std::string_view relative) const { return _root / std::filesystem::path(relative); }

		static void Frames(u32 count) {
			FrameTime clock;
			clock.deltaTime = 1.0f / 60.0f;
			clock.unscaledDeltaTime = clock.deltaTime;
			clock.fixedDeltaTime = clock.deltaTime;
			clock.maximumDeltaTime = 1000.0f;
			Time::FrameScope scope{clock};
			FrameStageArgs args;
			for (u32 frame = 0; frame < count; ++frame) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
				FrameStages::Run(FrameStage::EndFrame, args);
			}
		}

		static bool FramesUntil(const std::function<bool()>& done) {
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			while (std::chrono::steady_clock::now() < limit) {
				if (done()) {
					return true;
				}
				Frames(1);
			}
			return done();
		}

		std::filesystem::path _root;
		SettingsPaths _paths;
		ModuleHandle _module;
		const void* _base = nullptr;
		bool _jobs = false;
		Handle<Scene> _scene;
	};

} // namespace TerrainEditorTest
