#include "Sources/TileReader.h"

#include "Shalltear/Core/Log.h"

#include "Edit/HotTiles.h"
#include "Tiles/TileFile.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		bool Before(const TileFile& a, const TileFile& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		u64 PackTile(i32 tileX, i32 tileZ) {
			return (static_cast<u64>(static_cast<u32>(tileZ)) << 32) | static_cast<u32>(tileX);
		}

		constexpr u32 LOADED_TILES = 8;

	} // anonymous namespace

	void TileReader::CountLoad() {
		_loads.fetch_add(1, std::memory_order_relaxed);
		if (std::this_thread::get_id() == _owner) {
			_ownerLoads.fetch_add(1, std::memory_order_relaxed);
		}
	}

	u64 TileReader::CoolSerial() const {
		return _hot ? _hot->GetCoolSerial() : 0;
	}

	void TileReader::DropCachesAfterCooling() {
		const u64 cooled = CoolSerial();
		if (cooled == _seenCool.load(std::memory_order_acquire)) {
			return;
		}
		std::lock_guard<std::mutex> lock(_mutex);
		_seenCool.store(cooled, std::memory_order_release);
		_slots.clear();
		_edges.clear();
		_loaded.clear();
	}

	bool TileReader::KeepEdges(i32 tileX, i32 tileZ, std::span<const u16> heights, u64 cool, Edges& out) {
		const u32 side = TileSamples(_grid.tilePages);
		Edges edges;
		if (heights.size() == static_cast<size_t>(side) * side) {
			edges.lastRow.assign(heights.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(side - 1) * side), heights.end());
			edges.lastColumn.resize(side);
			for (u32 row = 0; row < side; ++row) {
				edges.lastColumn[row] = heights[static_cast<size_t>(row) * side + side - 1];
			}
		}
		std::lock_guard<std::mutex> lock(_mutex);
		if (CoolSerial() != cool) {
			out = std::move(edges);
		} else {
			out = _edges.try_emplace(PackTile(tileX, tileZ), std::move(edges)).first->second;
		}
		return !out.lastRow.empty();
	}

	bool TileReader::FindEdges(i32 tileX, i32 tileZ, Edges& out) {
		const u64 cool = CoolSerial();
		{
			std::lock_guard<std::mutex> lock(_mutex);
			const auto at = _edges.find(PackTile(tileX, tileZ));
			if (at != _edges.end()) {
				out = at->second;
				return !out.lastRow.empty();
			}
		}
		const TileFile* file = Find(tileX, tileZ);
		if (!file) {
			return false;
		}
		CountLoad();
		TileData data;
		str error;
		const bool read = LoadTile(file->path, data, error) && data.tilePages == _grid.tilePages && data.x == tileX && data.z == tileZ;
		const bool edges = KeepEdges(tileX, tileZ, read ? std::span<const u16>(data.heights) : std::span<const u16>(), cool, out);
		if (read) {
			std::lock_guard<std::mutex> lock(_mutex);
			if (CoolSerial() == cool) {
				if (_loaded.size() >= LOADED_TILES) {
					_loaded.erase(_loaded.begin());
				}
				Loaded& loaded = _loaded.emplace_back();
				loaded.x = tileX;
				loaded.z = tileZ;
				loaded.data = std::move(data);
			}
		}
		return edges;
	}

	bool TileReader::TakeLoaded(i32 tileX, i32 tileZ, TileData& out) {
		std::lock_guard<std::mutex> lock(_mutex);
		for (auto at = _loaded.begin(); at != _loaded.end(); ++at) {
			if (at->x == tileX && at->z == tileZ) {
				out = std::move(at->data);
				_loaded.erase(at);
				return true;
			}
		}
		return false;
	}

	void TileReader::TakeSharedSamples(i32 tileX, i32 tileZ, Vector<u16>& heights) {
		const u32 side = TileSamples(_grid.tilePages);
		const u32 last = side - 1;
		Vector<u64> owners{GetMemoryResource(MemTag::Editor)};
		const auto take = [&](size_t index, u16 value, i32 ownerX, i32 ownerZ) {
			if (heights[index] == value) {
				return;
			}
			heights[index] = value;
			const u64 owner = PackTile(ownerX, ownerZ);
			if (std::find(owners.begin(), owners.end(), owner) == owners.end()) {
				owners.push_back(owner);
			}
		};
		Edges left;
		Edges below;
		Edges other;
		const bool hasLeft = FindEdges(tileX - 1, tileZ, left);
		const bool hasBelow = FindEdges(tileX, tileZ - 1, below);
		if (hasLeft) {
			for (u32 row = 1; row < last; ++row) {
				take(static_cast<size_t>(row) * side, left.lastColumn[row], tileX - 1, tileZ);
			}
			take(static_cast<size_t>(last) * side, left.lastColumn[last], tileX - 1, tileZ);
		}
		if (hasBelow) {
			for (u32 column = 1; column < last; ++column) {
				take(column, below.lastRow[column], tileX, tileZ - 1);
			}
			take(last, below.lastRow[last], tileX, tileZ - 1);
		} else if (FindEdges(tileX + 1, tileZ - 1, other)) {
			take(last, other.lastRow[0], tileX + 1, tileZ - 1);
		}
		if (FindEdges(tileX - 1, tileZ - 1, other)) {
			take(0, other.lastRow[last], tileX - 1, tileZ - 1);
		} else if (hasBelow) {
			take(0, below.lastRow[0], tileX, tileZ - 1);
		} else if (hasLeft) {
			take(0, left.lastColumn[0], tileX - 1, tileZ);
		}
		if (owners.empty()) {
			return;
		}
		const u64 self = PackTile(tileX, tileZ);
		std::lock_guard<std::mutex> lock(_mutex);
		for (const u64 owner : owners) {
			const std::pair<u64, u64> pair{owner, self};
			if (std::find(_reported.begin(), _reported.end(), pair) != _reported.end()) {
				continue;
			}
			_reported.push_back(pair);
			SLT_LOG_WARN("Terrain", "tiles ({}, {}) and ({}, {}) don't agree on their shared samples (using the 1st tile's)", static_cast<i32>(owner & 0xFFFFFFFFu),
						 static_cast<i32>(owner >> 32), tileX, tileZ);
		}
	}

	TileReader::TileReader(const TerrainGrid& grid, std::span<const TileFile> tiles, u32 capacity, std::shared_ptr<HotTileSet> hot)
		: _grid(grid), _hot(std::move(hot)), _owner(std::this_thread::get_id()), _capacity(std::max(capacity, 1u)) {
		_seenCool.store(CoolSerial(), std::memory_order_relaxed);
		_files.assign(tiles.begin(), tiles.end());
		std::stable_sort(_files.begin(), _files.end(), Before);
		_files.erase(std::unique(_files.begin(), _files.end(), [](const TileFile& a, const TileFile& b) { return a.x == b.x && a.z == b.z; }),
					 _files.end());
		_coords.reserve(_files.size());
		for (const TileFile& file : _files) {
			_coords.push_back(TileCoord{file.x, file.z});
		}
		_slots.reserve(_capacity);
	}

	std::unique_ptr<TileReader> TileReader::MakeSibling(u32 capacity) const {
		return std::make_unique<TileReader>(_grid, std::span<const TileFile>(_files), capacity, _hot);
	}

	const TileFile* TileReader::Find(i32 tileX, i32 tileZ) const {
		const TileFile wanted{tileX, tileZ, Path()};
		const auto at = std::lower_bound(_files.begin(), _files.end(), wanted, Before);
		return at != _files.end() && at->x == tileX && at->z == tileZ ? &*at : nullptr;
	}

	std::shared_ptr<const DecodedTile> TileReader::FindCached(i32 tileX, i32 tileZ) {
		DropCachesAfterCooling();
		std::lock_guard<std::mutex> lock(_mutex);
		for (const Slot& slot : _slots) {
			if (slot.tile->x == tileX && slot.tile->z == tileZ) {
				return slot.tile;
			}
		}
		return nullptr;
	}

	bool TileReader::ReadPageNodes(PageKey key, std::span<PageNode> out, str& outError) {
		const i32 perTile = static_cast<i32>(_grid.tilePages >> key.level);
		const i32 tileX = FloorDivide(key.x, perTile);
		const i32 tileZ = FloorDivide(key.z, perTile);
		const u32 pageX = static_cast<u32>(key.x - tileX * perTile);
		const u32 pageZ = static_cast<u32>(key.z - tileZ * perTile);
		if (_hot) {
			std::shared_lock<std::shared_mutex> hotLock(_hot->GetMutex());
			if (const DecodedTile* hot = _hot->FindDataLocked(tileX, tileZ)) {
				GetPageNodes(hot->patches, key.level, pageX, pageZ, out);
				return true;
			}
		}
		const std::shared_ptr<const DecodedTile> tile = Get(tileX, tileZ, outError);
		if (!tile) {
			return false;
		}
		GetPageNodes(tile->patches, key.level, pageX, pageZ, out);
		return true;
	}

	std::shared_ptr<const DecodedTile> TileReader::Get(i32 tileX, i32 tileZ, str& outError) {
		DropCachesAfterCooling();
		const u64 cool = CoolSerial();
		{
			std::lock_guard<std::mutex> lock(_mutex);
			for (Slot& slot : _slots) {
				if (slot.tile->x == tileX && slot.tile->z == tileZ) {
					slot.used = ++_clock;
					return slot.tile;
				}
			}
		}
		const TileFile* file = Find(tileX, tileZ);
		if (!file) {
			outError = std::format("tile ({}, {}) isn't in the terrain", tileX, tileZ);
			return nullptr;
		}
		TileData data;
		str error;
		Edges kept;
		if (!TakeLoaded(tileX, tileZ, data)) {
			CountLoad();
			if (!LoadTile(file->path, data, error)) {
				KeepEdges(tileX, tileZ, {}, cool, kept);
				outError = std::format("tile ({}, {}): {}", tileX, tileZ, error);
				return nullptr;
			}
			if (data.tilePages != _grid.tilePages || data.x != tileX || data.z != tileZ) {
				KeepEdges(tileX, tileZ, {}, cool, kept);
				outError = std::format("tile ({}, {}) has place ({}, {}) and {} pages a side (the terrain has {})", tileX, tileZ, data.x, data.z,
									   data.tilePages, _grid.tilePages);
				return nullptr;
			}
			KeepEdges(tileX, tileZ, data.heights, cool, kept);
		}
		TakeSharedSamples(tileX, tileZ, data.heights);
		auto decoded = std::make_shared<DecodedTile>();
		decoded->x = tileX;
		decoded->z = tileZ;
		decoded->heights = std::move(data.heights);
		DeriveTilePatches(decoded->heights, _grid.tilePages, decoded->patches);
		decoded->weights = std::move(data.weights);
		decoded->holes = std::move(data.holes);
		decoded->details = std::move(data.details);
		decoded->trees = std::move(data.trees);
		decoded->flags = data.flags;
		decoded->unknown = std::move(data.unknown);

		std::lock_guard<std::mutex> lock(_mutex);
		if (CoolSerial() != cool) {
			return decoded;
		}
		for (Slot& slot : _slots) {
			if (slot.tile->x == tileX && slot.tile->z == tileZ) {
				slot.used = ++_clock;
				return slot.tile;
			}
		}
		if (_slots.size() < _capacity) {
			_slots.push_back(Slot{decoded, ++_clock});
			return decoded;
		}
		Slot* oldest = &_slots.front();
		for (Slot& slot : _slots) {
			oldest = slot.used < oldest->used ? &slot : oldest;
		}
		*oldest = Slot{decoded, ++_clock};
		return decoded;
	}

	template <typename Visit>
	bool TileReader::ForEachTile(const SampleRect& rect, bool firstLast, str& outError, Visit&& visit) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _grid.tilePages);
		const i32 fromZ = FloorDivide(rect.firstZ, cells) - 1;
		const i32 toZ = FloorDivide(rect.lastZ, cells);
		const i32 fromX = FloorDivide(rect.firstX, cells) - 1;
		const i32 toX = FloorDivide(rect.lastX, cells);
		bool any = false;
		for (i32 stepZ = 0; stepZ <= toZ - fromZ; ++stepZ) {
			const i32 tileZ = firstLast ? toZ - stepZ : fromZ + stepZ;
			for (i32 stepX = 0; stepX <= toX - fromX; ++stepX) {
				const i32 tileX = firstLast ? toX - stepX : fromX + stepX;
				if (!Find(tileX, tileZ)) {
					continue;
				}
				const SampleRect part{std::max(rect.firstX, tileX * cells), std::max(rect.firstZ, tileZ * cells), std::min(rect.lastX, (tileX + 1) * cells),
									  std::min(rect.lastZ, (tileZ + 1) * cells)};
				if (part.firstX > part.lastX || part.firstZ > part.lastZ) {
					continue;
				}
				if (_hot) {
					std::shared_lock<std::shared_mutex> hotLock(_hot->GetMutex());
					if (const DecodedTile* hot = _hot->FindDataLocked(tileX, tileZ)) {
						visit(*hot, part, tileX * cells, tileZ * cells);
						any = true;
						continue;
					}
				}
				const std::shared_ptr<const DecodedTile> tile = Get(tileX, tileZ, outError);
				if (!tile) {
					return false;
				}
				visit(*tile, part, tileX * cells, tileZ * cells);
				any = true;
			}
		}
		if (!any) {
			outError = std::format("no tile under samples ({}, {}) to ({}, {})", rect.firstX, rect.firstZ, rect.lastX, rect.lastZ);
		}
		return any;
	}

	bool TileReader::ReadHeights(const SampleRect& rect, Grid<u16>& out, str& outError) {
		const u32 width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		out.Reset(rect.firstX, rect.firstZ, width, height, 1);
		Vector<u8> written(static_cast<size_t>(width) * height, u8{0}, GetMemoryResource(MemTag::Editor));
		const size_t side = TileSamples(_grid.tilePages);
		const bool read = ForEachTile(rect, false, outError, [&](const DecodedTile& tile, const SampleRect& part, i32 originX, i32 originZ) {
			for (i32 z = part.firstZ; z <= part.lastZ; ++z) {
				const u16* from = tile.heights.data() + static_cast<size_t>(z - originZ) * side + (part.firstX - originX);
				std::memcpy(out.At(part.firstX, z), from, static_cast<size_t>(part.lastX - part.firstX + 1) * sizeof(u16));
				std::fill_n(written.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z - rect.firstZ) * width + (part.firstX - rect.firstX)),
							part.lastX - part.firstX + 1, u8{1});
			}
		});
		if (!read) {
			return false;
		}
		ExtendWritten(out, written);
		return true;
	}

	bool TileReader::ReadPlane(const SampleRect& rect, u16 plane, Grid<u8>& out, str& outError) {
		const u32 width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		out.Reset(rect.firstX, rect.firstZ, width, height, 1);
		Vector<u8> written(static_cast<size_t>(width) * height, u8{0}, GetMemoryResource(MemTag::Editor));
		const size_t side = TileSamples(_grid.tilePages);
		const bool read = ForEachTile(rect, true, outError, [&](const DecodedTile& tile, const SampleRect& part, i32 originX, i32 originZ) {
			const u8* values = nullptr;
			u8 fill = 0;
			if (plane == HOLE_PLANE) {
				values = tile.holes.empty() ? nullptr : tile.holes.data();
			} else if ((plane & DETAIL_PLANE) != 0) {
				for (const TileDetailDensity& detail : tile.details) {
					values = detail.kind == (plane & ~DETAIL_PLANE) ? detail.density.data() : values;
				}
			} else {
				for (const TileLayerWeights& weights : tile.weights) {
					values = weights.layer == plane ? weights.weights.data() : values;
				}
				fill = !values && plane == 0 && tile.weights.empty() ? u8{255} : u8{0};
			}
			for (i32 z = part.firstZ; z <= part.lastZ; ++z) {
				u8* to = out.At(part.firstX, z);
				const size_t count = static_cast<size_t>(part.lastX - part.firstX + 1);
				if (values) {
					std::memcpy(to, values + static_cast<size_t>(z - originZ) * side + (part.firstX - originX), count);
				} else {
					std::memset(to, fill, count);
				}
				std::fill_n(written.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z - rect.firstZ) * width + (part.firstX - rect.firstX)), count,
							u8{1});
			}
		});
		if (!read) {
			return false;
		}
		ExtendWritten(out, written);
		return true;
	}

	bool TileReader::ListPlanes(const SampleRect& rect, Vector<u16>& out, str& outError) {
		out.clear();
		bool holes = false;
		const bool read = ForEachTile(rect, false, outError, [&](const DecodedTile& tile, const SampleRect&, i32, i32) {
			if (tile.weights.empty()) {
				out.push_back(0);
			}
			for (const TileLayerWeights& weights : tile.weights) {
				out.push_back(weights.layer);
			}
			holes = holes || !tile.holes.empty();
		});
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
		if (holes) {
			out.push_back(HOLE_PLANE);
		}
		return read;
	}

	bool TileReader::ListDetailKinds(const SampleRect& rect, Vector<u16>& out, str& outError) {
		out.clear();
		const bool read = ForEachTile(rect, false, outError, [&](const DecodedTile& tile, const SampleRect&, i32, i32) {
			for (const TileDetailDensity& detail : tile.details) {
				out.push_back(detail.kind);
			}
		});
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return read;
	}

} // namespace Shalltear::TerrainTools
