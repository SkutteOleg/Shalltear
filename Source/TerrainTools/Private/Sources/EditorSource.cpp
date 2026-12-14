#include "Sources/EditorSource.h"

#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "Derive/PageDetails.h"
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

		i32 CeilDivide(i32 value, i32 divisor) {
			return -FloorDivide(-value, divisor);
		}

	} // anonymous namespace

	EditorSource::EditorSource(const TerrainGrid& grid, std::span<const TileFile> tiles, const Path& farCache, std::shared_ptr<HotTileSet> hot)
		: _hot(hot), _reader(grid, tiles, DECODED_TILES, hot) {
		_tileLevels = TileLevelCount(grid.tilePages);
		_seenFinal = _hot ? _hot->GetFinalSerial() : 0;
		const u32 top = TopLevelOf(_reader.GetCoords(), grid.tilePages);
		if (top >= _tileLevels && !farCache.ToString().empty()) {
			_far = std::make_unique<FarCache>(_reader, farCache);
			_farBuilding.store(true, std::memory_order_release);
			RefreshFarPages();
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

	void EditorSource::RefreshFarPages() {
		if (!_far) {
			return;
		}
		std::unique_lock<std::mutex> lock(_farMutex);
		_farAgain = true;
		if (_farRunning) {
			return;
		}
		_farRunning = true;
		if (_farJob.IsValid()) {
			JobSystem::WaitFor(_farJob);
			_farJob = JobHandle{};
		}
		if (JobSystem::GetWorkerCount() == 0) {
			lock.unlock();
			RunFarCache();
			return;
		}
		_farJob = JobSystem::Submit([this]() { RunFarCache(); }, JobType::LongRunning);
	}

	bool EditorSource::IsFarCacheUpdating() const {
		std::lock_guard<std::mutex> lock(_farMutex);
		return _farRunning;
	}

	void EditorSource::RunFarCache() {
		for (;;) {
			{
				std::lock_guard<std::mutex> lock(_farMutex);
				if (!_farAgain || _cancel.load(std::memory_order_relaxed)) {
					_farRunning = false;
					return;
				}
				_farAgain = false;
			}
			if (!_far->Update(&_farProgress, &_cancel) && !_cancel.load(std::memory_order_relaxed)) {
				SLT_LOG_WARN("Terrain", "far pages of '{}' couldn't be built (only its tiles' levels drawn)", _far->GetFile().ToString());
			}
			_farBuilding.store(false, std::memory_order_release);
		}
	}

	bool EditorSource::IsReady() const {
		return !_far || !_farBuilding.load(std::memory_order_acquire);
	}

	u64 EditorSource::GetRevision(PageKey key) const {
		return key.level >= _tileLevels && _far ? _far->GetGeneration() : 0;
	}

	void EditorSource::Update() {
		if (!_hot) {
			return;
		}
		const u64 finals = _hot->GetFinalSerial();
		if (finals != _seenFinal) {
			_seenFinal = finals;
			RefreshFarPages();
		}
	}

	bool EditorSource::ListEdits(u64 since, Vector<PageEdit>& out) const {
		if (!_hot) {
			out.clear();
			return true;
		}
		return _hot->ListEdits(since, out);
	}

	bool EditorSource::Read(PageKey key, PageData& out) {
		out.editSerial = GetEditSerial();
		if (key.level >= _tileLevels) {
			return _far && _far->Read(key, out);
		}
		PageTexels texels;
		str error;
		if (!DeriveTilePage(_reader, key, out, texels, error)) {
			Report(key, error);
			return false;
		}
		BuildTextureChain(texels.normals.values, 2, true, out.normals);
		return true;
	}

	bool EditorSource::ReadDetails(PageKey key, Vector<PageDetailPlane>& out) {
		str error;
		if (!ReadPageDetails(_reader, key, out, error)) {
			Report(key, error);
			return false;
		}
		return true;
	}

	bool EditorSource::ReadTrees(PageKey key, Vector<PageTree>& out) {
		str error;
		if (!ReadPageTrees(_reader, key, out, error)) {
			Report(key, error);
			return false;
		}
		return true;
	}

	bool EditorSource::Patch(PageKey key, const PageEdit& edit, PageData& page, PagePatch& out) {
		if (key.level >= _tileLevels || page.heights.size() != PAGE_SAMPLE_COUNT) {
			return false;
		}
		const TerrainGrid& grid = GetGrid();
		const i32 step = 1 << key.level;
		const i32 cells = static_cast<i32>(PAGE_CELLS);
		const i32 baseX = key.x * cells * step;
		const i32 baseZ = key.z * cells * step;
		str error;
		if ((edit.planes & EDIT_WEIGHTS) != 0 || page.normals.size() != PAGE_TEXTURE_BYTES) {
			PageData fresh;
			PageTexels texels;
			if (!DeriveTilePage(_reader, key, fresh, texels, error)) {
				Report(key, error);
				return false;
			}
			BuildTextureChain(texels.normals.values, 2, true, fresh.normals);
			fresh.editSerial = page.editSerial;
			page = std::move(fresh);
			out.whole = true;
			return true;
		}
		if ((edit.planes & EDIT_HEIGHTS) == 0) {
			return false;
		}
		const i32 firstX = std::max(0, CeilDivide(edit.firstX - baseX, step));
		const i32 firstZ = std::max(0, CeilDivide(edit.firstZ - baseZ, step));
		const i32 lastX = std::min(cells, FloorDivide(edit.lastX - baseX, step));
		const i32 lastZ = std::min(cells, FloorDivide(edit.lastZ - baseZ, step));
		if (firstX <= lastX && firstZ <= lastZ) {
			Grid<u16> level0;
			const SampleRect read{baseX + firstX * step, baseZ + firstZ * step, baseX + lastX * step, baseZ + lastZ * step};
			if (!_reader.ReadHeights(read, level0, error)) {
				Report(key, error);
				return false;
			}
			for (i32 z = firstZ; z <= lastZ; ++z) {
				u16* to = page.heights.data() + static_cast<size_t>(z) * PAGE_SAMPLES;
				for (i32 x = firstX; x <= lastX; ++x) {
					to[x] = *level0.At(baseX + x * step, baseZ + z * step);
				}
			}
			out.heights = PageRect{firstX, firstZ, lastX, lastZ};
		}
		if (!_reader.ReadPageNodes(key, page.nodes, error)) {
			Report(key, error);
			return false;
		}
		i32 lowX = edit.firstX - 1;
		i32 lowZ = edit.firstZ - 1;
		i32 highX = edit.lastX + 1;
		i32 highZ = edit.lastZ + 1;
		for (u32 at = 0; at < key.level; ++at) {
			lowX = FloorDivide(lowX, 2);
			lowZ = FloorDivide(lowZ, 2);
			highX = FloorDivide(highX + 1, 2);
			highZ = FloorDivide(highZ + 1, 2);
		}
		const i32 originX = key.x * cells - static_cast<i32>(PAGE_BORDER);
		const i32 originZ = key.z * cells - static_cast<i32>(PAGE_BORDER);
		const i32 texels = static_cast<i32>(PAGE_TEXELS);
		const SampleRect rect{std::max(lowX, originX), std::max(lowZ, originZ), std::min(highX, originX + texels - 1), std::min(highZ, originZ + texels - 1)};
		if (rect.firstX <= rect.lastX && rect.firstZ <= rect.lastZ) {
			Grid<u16> heights;
			if (!_reader.ReadHeights(NormalsRectHeights(key.level, rect), heights, error)) {
				Report(key, error);
				return false;
			}
			Grid<u8> normals;
			DeriveNormalsRect(heights, key.level, rect, grid.spacing, grid.heightStep, normals);
			const PageRect local{rect.firstX - originX, rect.firstZ - originZ, rect.lastX - originX, rect.lastZ - originZ};
			UpdateTextureChain(page.normals, normals.values, 2, true, local);
			out.normals = local;
		}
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
