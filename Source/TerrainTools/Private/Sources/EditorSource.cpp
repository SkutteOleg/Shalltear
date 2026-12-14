#include "Sources/EditorSource.h"

#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "Derive/PageTextures.h"

#include <algorithm>
#include <vector>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		struct LiveSources {
			std::mutex mutex;
			std::vector<EditorSource*> sources;
		};

		LiveSources& Live() {
			static LiveSources live;
			return live;
		}

	} // anonymous namespace

	EditorSource::EditorSource(const TerrainGrid& grid, std::span<const TileFile> tiles, const Path& farCache) : _reader(grid, tiles, DECODED_TILES) {
		_tileLevels = TileLevelCount(grid.tilePages);
		const u32 top = TopLevelOf(_reader.GetCoords(), grid.tilePages);
		if (top >= _tileLevels && !farCache.ToString().empty()) {
			_far = std::make_unique<FarCache>(_reader, farCache);
			_farBuilding.store(true, std::memory_order_release);
			if (JobSystem::GetWorkerCount() == 0) {
				BuildFarCache();
			} else {
				_farJob = JobSystem::Submit([this]() { BuildFarCache(); }, JobType::LongRunning);
			}
		}
		LiveSources& live = Live();
		std::lock_guard<std::mutex> lock(live.mutex);
		live.sources.push_back(this);
	}

	EditorSource::~EditorSource() {
		{
			LiveSources& live = Live();
			std::lock_guard<std::mutex> lock(live.mutex);
			live.sources.erase(std::remove(live.sources.begin(), live.sources.end(), this), live.sources.end());
		}
		_cancel.store(true, std::memory_order_relaxed);
		if (_farJob.IsValid()) {
			JobSystem::WaitFor(_farJob);
		}
	}

	void EditorSource::BuildFarCache() {
		if (!_far->Update(&_farProgress, &_cancel) && !_cancel.load(std::memory_order_relaxed)) {
			SLT_LOG_WARN("Terrain", "far pages of '{}' couldn't be built (only its tiles' levels drawn)", _far->GetFile().ToString());
		}
		_farBuilding.store(false, std::memory_order_release);
	}

	bool EditorSource::IsReady() const {
		return !_far || !_farBuilding.load(std::memory_order_acquire);
	}

	u64 EditorSource::GetRevision(PageKey key) const {
		return key.level >= _tileLevels && _far ? _far->GetGeneration() : 0;
	}

	bool EditorSource::Read(PageKey key, PageData& out) {
		if (key.level >= _tileLevels) {
			return _far && _far->Read(key, out);
		}
		Grid<u8> texels;
		str error;
		if (!DeriveTilePage(_reader, key, out, texels, error)) {
			Report(key, error);
			return false;
		}
		BuildTextureChain(texels.values, 2, true, out.normals);
		out.weights.clear();
		out.wide.clear();
		return true;
	}

	void EditorSource::Report(PageKey key, const str& error) {
		const i32 perTile = static_cast<i32>(GetGrid().tilePages >> key.level);
		const i32 tileX = FloorDivide(key.x, perTile);
		const i32 tileZ = FloorDivide(key.z, perTile);
		const u64 place = (static_cast<u64>(static_cast<u32>(tileZ)) << 32) | static_cast<u32>(tileX);
		std::lock_guard<std::mutex> lock(_reportMutex);
		if (std::find(_reported.begin(), _reported.end(), place) == _reported.end()) {
			_reported.push_back(place);
			SLT_LOG_WARN("Terrain", "{}", error);
		}
	}

	void EditorSource::ForEachLive(void (*visit)(EditorSource& source, void* user), void* user) {
		LiveSources& live = Live();
		std::lock_guard<std::mutex> lock(live.mutex);
		for (EditorSource* source : live.sources) {
			visit(*source, user);
		}
	}

} // namespace Shalltear::TerrainTools
