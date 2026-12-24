#include "TerrainEditor.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Editor/EditorTasks.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include "Encode/Encode.h"
#include "Sources/EditorSource.h"
#include "TerrainRuntime.h"

#include <algorithm>
#include <format>
#include <vector>

namespace Shalltear::TerrainEditor {

	namespace {

		struct FarTask {
			const TerrainTools::EditorSource* source = nullptr;
			u64 task = 0;
		};

		struct Polled {
			std::vector<FarTask>* tasks = nullptr;
			std::vector<const TerrainTools::EditorSource*> building;
			const void* owner = nullptr;
		};

		std::vector<FarTask>& Tasks() {
			static std::vector<FarTask> tasks;
			return tasks;
		}

		const void* _owner = nullptr;

		constexpr f64 COOK_READER_IDLE_SECONDS = 5.0;

		TerrainImpl::IPageSource* MakeSource(const TerrainAsset& asset, void*) {
			TerrainImpl::TerrainGrid grid;
			grid.spacing = asset.spacing;
			grid.heightBase = asset.heightBase;
			grid.heightStep = asset.heightStep;
			grid.tilePages = asset.tilePages;
			Vector<TerrainTools::TileFile> files{GetMemoryResource(MemTag::Editor)};
			u32 unknown = 0;
			for (u32 index = 0; index < asset.GetTileCount(); ++index) {
				TerrainTileRef ref;
				if (!asset.GetTile(index, ref)) {
					continue;
				}
				const Path place = AssetDatabase::LookupPath(ref.tile);
				if (place.ToString().empty()) {
					++unknown;
					continue;
				}
				files.push_back(TerrainTools::TileFile{ref.x, ref.z, FileSystem::Resolve(place), ref.tile});
			}
			if (unknown > 0) {
				SLT_LOG_WARN("Terrain", "'{}' lists {} tile(s) missing from the project (drawn as holes)", asset.virtualPath, unknown);
			}
			if (files.empty()) {
				return nullptr;
			}
			const Path cache = FileSystem::Resolve(Path(std::format("project://Library/Terrain/{}.slterrainfar", asset.assetId.ToString())));
			return New<TerrainTools::EditorSource>(MemTag::Scene, grid, files, cache, TerrainTools::HotTilesFor(asset.assetId, grid));
		}

		void Poll(const FrameStageArgs&, void*) {
			TerrainTools::ReleaseCookReaders(COOK_READER_IDLE_SECONDS);
			Polled polled;
			polled.tasks = &Tasks();
			polled.owner = _owner;
			TerrainTools::EditorSource::ForEachLive(
				[](TerrainTools::EditorSource& source, void* user) {
					auto& state = *static_cast<Polled*>(user);
					if (!source.IsFarCacheBuilding()) {
						return;
					}
					state.building.push_back(&source);
					auto at = std::find_if(state.tasks->begin(), state.tasks->end(), [&](const FarTask& task) { return task.source == &source; });
					if (at == state.tasks->end()) {
						state.tasks->push_back(FarTask{&source, EditorTasks::Begin({"Terrain far pages", {}}, state.owner)});
						at = state.tasks->end() - 1;
					}
					EditorTasks::Report(at->task, "Terrain far pages", source.GetFarProgress());
				},
				&polled);
			std::vector<FarTask>& tasks = Tasks();
			for (size_t at = tasks.size(); at-- > 0;) {
				if (std::find(polled.building.begin(), polled.building.end(), tasks[at].source) == polled.building.end()) {
					EditorTasks::End(tasks[at].task);
					tasks.erase(tasks.begin() + static_cast<std::ptrdiff_t>(at));
				}
			}
		}

	} // anonymous namespace

	void RegisterSources(const void* owner) {
		_owner = owner;
		TerrainImpl::RegisterSourceFactory(&MakeSource, nullptr, owner);
		FrameStages::Register(FrameStage::Update, FrameStagePosition::Late, &Poll, nullptr, owner);
	}

} // namespace Shalltear::TerrainEditor
