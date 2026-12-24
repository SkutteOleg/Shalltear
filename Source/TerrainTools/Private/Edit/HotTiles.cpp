#include "Edit/HotTiles.h"

#include "Shalltear/Core/Log.h"

#include "Derive/Derive.h"
#include "Tiles/TileFile.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <vector>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		struct Registry {
			std::mutex mutex;
			std::vector<std::pair<Guid, std::shared_ptr<HotTileSet>>> sets;
		};

		Registry& GetRegistry() {
			static Registry registry;
			return registry;
		}

		u64 HashInto(u64 hash, const void* data, size_t size) {
			const u8* bytes = static_cast<const u8*>(data);
			size_t at = 0;
			for (; at + 8 <= size; at += 8) {
				u64 word = 0;
				std::memcpy(&word, bytes + at, 8);
				hash = (hash ^ word) * 0x100000001B3ull;
				hash ^= hash >> 29;
			}
			for (; at < size; ++at) {
				hash = (hash ^ bytes[at]) * 0x100000001B3ull;
			}
			return hash ^ (size * 0x9E3779B97F4A7C15ull);
		}

	} // anonymous namespace

	HotTileSet::HotTileSet(const TerrainGrid& grid) : _grid(grid) {}

	HotTile* HotTileSet::Find(i32 x, i32 z) {
		for (const std::unique_ptr<HotTile>& tile : _tiles) {
			if (tile->x == x && tile->z == z) {
				return tile.get();
			}
		}
		return nullptr;
	}

	bool HotTileSet::IsHot(i32 x, i32 z) const {
		std::shared_lock lock(_mutex);
		return FindDataLocked(x, z) != nullptr;
	}

	bool HotTileSet::FindAsset(const Guid& asset, i32& outX, i32& outZ) const {
		std::shared_lock lock(_mutex);
		for (const std::unique_ptr<HotTile>& tile : _tiles) {
			if (tile->asset == asset) {
				outX = tile->x;
				outZ = tile->z;
				return true;
			}
		}
		return false;
	}

	const DecodedTile* HotTileSet::FindDataLocked(i32 x, i32 z) const {
		for (const std::unique_ptr<HotTile>& tile : _tiles) {
			if (tile->x == x && tile->z == z) {
				return tile->data.get();
			}
		}
		return nullptr;
	}

	bool HotTileSet::Heat(i32 x, i32 z, const Path& physicalPath, const Guid& asset, const DecodedTile* decoded, str& outError) {
		if (Find(x, z)) {
			return true;
		}
		auto data = std::make_shared<DecodedTile>();
		data->x = x;
		data->z = z;
		if (decoded && decoded->x == x && decoded->z == z) {
			data->heights = decoded->heights;
			data->patches = decoded->patches;
			data->weights = decoded->weights;
			data->holes = decoded->holes;
			data->details = decoded->details;
			data->trees = decoded->trees;
			data->flags = decoded->flags;
			data->unknown = decoded->unknown;
		} else {
			TileData file;
			if (!LoadTile(physicalPath, file, outError)) {
				outError = std::format("tile ({}, {}): {}", x, z, outError);
				return false;
			}
			if (file.tilePages != _grid.tilePages || file.x != x || file.z != z) {
				outError = std::format("tile ({}, {}) has place ({}, {}) and {} pages a side (the terrain has {})", x, z, file.x, file.z, file.tilePages,
									   _grid.tilePages);
				return false;
			}
			data->heights = std::move(file.heights);
			data->weights = std::move(file.weights);
			data->holes = std::move(file.holes);
			data->details = std::move(file.details);
			data->trees = std::move(file.trees);
			data->flags = file.flags;
			data->unknown = std::move(file.unknown);
			DeriveTilePatches(data->heights, _grid.tilePages, data->patches);
		}
		auto tile = std::make_unique<HotTile>();
		tile->x = x;
		tile->z = z;
		tile->asset = asset;
		tile->path = physicalPath;
		tile->data = std::move(data);
		std::unique_lock lock(_mutex);
		_tiles.push_back(std::move(tile));
		return true;
	}

	void HotTileSet::MarkHeights(HotTile& tile, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ) {
		const i32 side = static_cast<i32>(GetSide());
		firstX = std::max(firstX, 0);
		firstZ = std::max(firstZ, 0);
		lastX = std::min(lastX, side - 1);
		lastZ = std::min(lastZ, side - 1);
		if (firstX > lastX || firstZ > lastZ) {
			return;
		}
		UpdateTilePatches(tile.data->heights, firstX, firstZ, lastX, lastZ, tile.data->patches, true);
		SampleRect& rough = tile.rough;
		if (rough.lastX < rough.firstX) {
			rough = SampleRect{firstX, firstZ, lastX, lastZ};
		} else {
			rough = SampleRect{std::min(rough.firstX, firstX), std::min(rough.firstZ, firstZ), std::max(rough.lastX, lastX), std::max(rough.lastZ, lastZ)};
		}
		MarkDirty(tile);
	}

	void HotTileSet::MarkDirty(HotTile& tile) {
		if (!tile.dirty && tile.asset.IsValid()) {
			_heated.push_back(tile.asset);
		}
		tile.dirty = true;
	}

	void HotTileSet::RefinePatches() {
		for (const std::unique_ptr<HotTile>& tile : _tiles) {
			SampleRect& rough = tile->rough;
			if (rough.lastX >= rough.firstX) {
				UpdateTilePatches(tile->data->heights, rough.firstX, rough.firstZ, rough.lastX, rough.lastZ, tile->data->patches);
				rough = SampleRect{0, 0, -1, -1};
			}
		}
	}

	void HotTileSet::NoteEdit(const PageEdit& edit) {
		{
			std::lock_guard lock(_editMutex);
			const u64 serial = _editSerial.load(std::memory_order_relaxed) + 1;
			if (_edits.size() >= KEPT_EDITS) {
				_edits.erase(_edits.begin(), _edits.begin() + static_cast<std::ptrdiff_t>(KEPT_EDITS / 4));
			}
			_edits.emplace_back(serial, edit);
			_editSerial.store(serial, std::memory_order_release);
		}
		if (edit.final && (edit.planes & (EDIT_HEIGHTS | EDIT_WEIGHTS)) != 0) {
			_finalSerial.fetch_add(1, std::memory_order_acq_rel);
		}
	}

	bool HotTileSet::ListEdits(u64 since, Vector<PageEdit>& out) const {
		out.clear();
		std::lock_guard lock(_editMutex);
		if (_edits.empty()) {
			return since >= _editSerial.load(std::memory_order_relaxed);
		}
		if (since + 1 < _edits.front().first) {
			return false;
		}
		for (const auto& [serial, edit] : _edits) {
			if (serial > since) {
				out.push_back(edit);
			}
		}
		return true;
	}

	bool HotTileSet::Save(HotTile& tile, str& outError) {
		TileData file;
		{
			std::shared_lock lock(_mutex);
			file.tilePages = _grid.tilePages;
			file.x = tile.x;
			file.z = tile.z;
			file.flags = tile.data->flags;
			file.heights = tile.data->heights;
			for (const TileLayerWeights& weights : tile.data->weights) {
				file.weights.push_back(weights);
			}
			file.holes = tile.data->holes;
			file.details = tile.data->details;
			file.trees = tile.data->trees;
			for (const TileChunk& chunk : tile.data->unknown) {
				file.unknown.push_back(chunk);
			}
		}
		if (!SaveTile(tile.path, file, outError)) {
			outError = std::format("tile ({}, {}) at '{}': {}", tile.x, tile.z, tile.path.ToString(), outError);
			return false;
		}
		tile.dirty = false;
		return true;
	}

	void HotTileSet::Cool() {
		std::unique_lock lock(_mutex);
		const size_t before = _tiles.size();
		std::erase_if(_tiles, [](const std::unique_ptr<HotTile>& tile) { return !tile->dirty && tile->strokes == 0; });
		if (before != _tiles.size()) {
			_coolSerial.fetch_add(1, std::memory_order_acq_rel);
		}
	}

	void HotTileSet::Discard(i32 x, i32 z) {
		{
			std::unique_lock lock(_mutex);
			const size_t before = _tiles.size();
			std::erase_if(_tiles, [x, z](const std::unique_ptr<HotTile>& tile) { return tile->x == x && tile->z == z; });
			if (before == _tiles.size()) {
				return;
			}
			_coolSerial.fetch_add(1, std::memory_order_acq_rel);
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * _grid.tilePages);
		PageEdit edit;
		edit.firstX = x * cells;
		edit.firstZ = z * cells;
		edit.lastX = (x + 1) * cells;
		edit.lastZ = (z + 1) * cells;
		edit.planes = EDIT_HEIGHTS | EDIT_WEIGHTS;
		edit.final = true;
		NoteEdit(edit);
	}

	void HotTileSet::DiscardAll() {
		{
			std::unique_lock lock(_mutex);
			if (_tiles.empty()) {
				return;
			}
			_tiles.clear();
		}
		NoteFilesChanged();
	}

	void HotTileSet::NoteFilesChanged() {
		_coolSerial.fetch_add(1, std::memory_order_acq_rel);
		PageEdit edit;
		edit.firstX = edit.firstZ = std::numeric_limits<i32>::min() / 2;
		edit.lastX = edit.lastZ = std::numeric_limits<i32>::max() / 2;
		edit.planes = EDIT_HEIGHTS | EDIT_WEIGHTS;
		edit.final = true;
		NoteEdit(edit);
	}

	u32 HotTileSet::GetHotCount() const {
		std::shared_lock lock(_mutex);
		return static_cast<u32>(_tiles.size());
	}

	u32 HotTileSet::GetDirtyCount() const {
		std::shared_lock lock(_mutex);
		return static_cast<u32>(std::count_if(_tiles.begin(), _tiles.end(), [](const std::unique_ptr<HotTile>& tile) { return tile->dirty; }));
	}

	void HotTileSet::ListHot(Vector<TileCoord>& out) const {
		std::shared_lock lock(_mutex);
		out.clear();
		for (const std::unique_ptr<HotTile>& tile : _tiles) {
			out.push_back(TileCoord{tile->x, tile->z});
		}
	}

	void HotTileSet::TakeHeated(Vector<Guid>& out) {
		std::unique_lock lock(_mutex);
		out.assign(_heated.begin(), _heated.end());
		_heated.clear();
	}

	bool HotTileSet::HashTile(i32 x, i32 z, u64& outKey) const {
		std::shared_lock lock(_mutex);
		const DecodedTile* data = FindDataLocked(x, z);
		if (!data) {
			return false;
		}
		u64 hash = 0x686F74ull ^ 0xCBF29CE484222325ull;
		hash = HashInto(hash, data->heights.data(), data->heights.size() * sizeof(u16));
		for (const TileLayerWeights& weights : data->weights) {
			hash = HashInto(hash, &weights.layer, sizeof(weights.layer));
			hash = HashInto(hash, weights.weights.data(), weights.weights.size());
		}
		hash = HashInto(hash, data->holes.data(), data->holes.size());
		outKey = hash == 0 ? 1 : hash;
		return true;
	}

	std::shared_ptr<HotTileSet> HotTilesFor(const Guid& terrain, const TerrainGrid& grid) {
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		for (const auto& [id, set] : registry.sets) {
			if (id == terrain) {
				const TerrainGrid& known = set->GetGrid();
				if (known.tilePages == grid.tilePages && known.spacing == grid.spacing && known.heightBase == grid.heightBase &&
					known.heightStep == grid.heightStep) {
					return set;
				}
			}
		}
		std::erase_if(registry.sets, [&terrain](const auto& entry) { return entry.first == terrain; });
		registry.sets.emplace_back(terrain, std::make_shared<HotTileSet>(grid));
		return registry.sets.back().second;
	}

	std::shared_ptr<HotTileSet> FindHotTiles(const Guid& terrain) {
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		for (const auto& [id, set] : registry.sets) {
			if (id == terrain) {
				return set;
			}
		}
		return nullptr;
	}

	std::shared_ptr<HotTileSet> FindHotTileSet(const Guid& tileAsset, i32& outX, i32& outZ) {
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		for (const auto& [id, set] : registry.sets) {
			if (set->FindAsset(tileAsset, outX, outZ)) {
				return set;
			}
		}
		return nullptr;
	}

	void ForEachHotTileSet(void (*visit)(HotTileSet& hot, void* user), void* user) {
		std::vector<std::shared_ptr<HotTileSet>> sets;
		{
			Registry& registry = GetRegistry();
			std::lock_guard lock(registry.mutex);
			for (const auto& entry : registry.sets) {
				sets.push_back(entry.second);
			}
		}
		for (const std::shared_ptr<HotTileSet>& set : sets) {
			visit(*set, user);
		}
	}

	u32 CountDirtyHotTiles() {
		u32 count = 0;
		ForEachHotTileSet([](HotTileSet& hot, void* user) { *static_cast<u32*>(user) += hot.GetDirtyCount(); }, &count);
		return count;
	}

	void ForgetHotTiles(const Guid& terrain) {
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		std::erase_if(registry.sets, [&terrain](const auto& entry) { return entry.first == terrain; });
	}

	void ForgetAllHotTiles() {
		Registry& registry = GetRegistry();
		std::lock_guard lock(registry.mutex);
		registry.sets.clear();
	}

} // namespace Shalltear::TerrainTools
