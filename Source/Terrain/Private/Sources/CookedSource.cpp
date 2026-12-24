#include "Sources/CookedSource.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include "Assets/TileAssetAccess.h"
#include "Details/DetailPlanes.h"

#include <algorithm>

namespace Shalltear::TerrainImpl {

	namespace {

		bool Before(const TileCoord& a, const TileCoord& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		i32 FloorDivide(i32 value, i32 divisor) {
			const i32 quotient = value / divisor;
			return quotient * divisor > value ? quotient - 1 : quotient;
		}

	} // anonymous namespace

	CookedSource::CookedSource(const TerrainAsset& asset, std::shared_ptr<const CookedTerrain> cooked) : _cooked(std::move(cooked)) {
		_grid.spacing = asset.spacing;
		_grid.heightBase = asset.heightBase;
		_grid.heightStep = asset.heightStep;
		_grid.tilePages = asset.tilePages;
		_tileLevels = TileLevelCount(_grid.tilePages);
		for (u32 index = 0; index < asset.GetTileCount(); ++index) {
			TerrainTileRef ref;
			if (asset.GetTile(index, ref)) {
				_coords.push_back(TileCoord{ref.x, ref.z});
				_tiles.push_back(Tile{ref.tile, nullptr, false});
			}
		}
	}

	u32 CookedSource::GetLoadedTileCount() {
		std::lock_guard<std::mutex> lock(_mutex);
		u32 count = 0;
		for (const Tile& tile : _tiles) {
			count += tile.cooked ? 1u : 0u;
		}
		return count;
	}

	std::shared_ptr<const CookedTile> CookedSource::TileAt(size_t index) {
		std::lock_guard<std::mutex> lock(_mutex);
		Tile& tile = _tiles[index];
		if (tile.cooked || tile.failed) {
			return tile.cooked;
		}
		Asset* loaded = AssetDatabase::LoadAssetByGuid(tile.guid);
		if (loaded && loaded->GetAssetTypeId() == TerrainTileAsset::GetReflectType()->name) {
			tile.cooked = TileAssetAccess::GetCooked(*static_cast<const TerrainTileAsset*>(loaded));
		}
		AssetDatabase::UnloadAsset(loaded);
		const TileCoord& coord = _coords[index];
		if (tile.cooked && (tile.cooked->header.x != coord.x || tile.cooked->header.z != coord.z || tile.cooked->header.tilePages != _grid.tilePages)) {
			tile.cooked = nullptr;
		}
		if (!tile.cooked) {
			tile.failed = true;
			SLT_LOG_WARN("Terrain", "tile ({}, {}) has no cooked pages in this build (nothing drawn there)", coord.x, coord.z);
		}
		return tile.cooked;
	}

	bool CookedSource::ReadRange(const CookedPayload& payload, u64 offset, u32 size, PageKey key, bool headOnly, PageData& out) const {
		Vector<u8> bytes(size, u8{0}, GetMemoryResource(MemTag::Scene));
		return payload.Read(offset, bytes) && ParseCookedPage(bytes, key, _cooked->formats, headOnly, out);
	}

	bool CookedSource::FindTile(PageKey key, size_t& outIndex, TileCoord& outPlace) const {
		if (key.level >= _tileLevels) {
			return false;
		}
		const i32 perTile = static_cast<i32>(_grid.tilePages >> key.level);
		outPlace = TileCoord{FloorDivide(key.x, perTile), FloorDivide(key.z, perTile)};
		const auto at = std::lower_bound(_coords.begin(), _coords.end(), outPlace, Before);
		if (at == _coords.end() || at->x != outPlace.x || at->z != outPlace.z) {
			return false;
		}
		outIndex = static_cast<size_t>(at - _coords.begin());
		return true;
	}

	bool CookedSource::ReadDetails(PageKey key, Vector<PageDetailPlane>& out) {
		out.clear();
		size_t found = 0;
		TileCoord place;
		if (key.level != 0 || !FindTile(key, found, place)) {
			return true;
		}
		const std::shared_ptr<const CookedTile> tile = TileAt(found);
		if (!tile) {
			return false;
		}
		const i32 index = TilePageIndex(tile->header.tilePages, place.x, place.z, key);
		if (index < 0 || static_cast<size_t>(index) >= tile->entries.size()) {
			return false;
		}
		const CookedPageEntry& entry = tile->entries[static_cast<size_t>(index)];
		if (entry.detailSize == 0) {
			return true;
		}
		Vector<u8> bytes(entry.detailSize, u8{0}, GetMemoryResource(MemTag::Scene));
		return tile->payload.Read(entry.detailOffset, bytes) && DecodeDetailPlanes(bytes, out);
	}

	bool CookedSource::ReadTrees(PageKey key, Vector<PageTree>& out) {
		out.clear();
		size_t found = 0;
		TileCoord place;
		if (key.level != 0 || !FindTile(key, found, place)) {
			return true;
		}
		const std::shared_ptr<const CookedTile> tile = TileAt(found);
		if (!tile) {
			return false;
		}
		const i32 index = TilePageIndex(tile->header.tilePages, place.x, place.z, key);
		if (index < 0 || static_cast<size_t>(index) >= tile->entries.size()) {
			return false;
		}
		const CookedPageEntry& entry = tile->entries[static_cast<size_t>(index)];
		if (entry.treeSize == 0) {
			return true;
		}
		if (entry.treeSize % sizeof(PageTree) != 0) {
			return false;
		}
		out.resize(entry.treeSize / sizeof(PageTree));
		return tile->payload.Read(entry.treeOffset, std::span<u8>(reinterpret_cast<u8*>(out.data()), entry.treeSize));
	}

	void CookedSource::Prepare(PageKey key) {
		size_t index = 0;
		TileCoord place;
		if (FindTile(key, index, place)) {
			TileAt(index);
		}
	}

	bool CookedSource::Read(PageKey key, PageData& out) {
		const bool headOnly = !_textures.load(std::memory_order_acquire);
		if (key.level >= _tileLevels) {
			for (const CookedFarEntry& entry : _cooked->far) {
				if (entry.level == key.level && entry.x == key.x && entry.z == key.z) {
					return ReadRange(_cooked->payload, entry.offset, headOnly ? entry.headSize : entry.size, key, headOnly, out);
				}
			}
			return false;
		}
		size_t found = 0;
		TileCoord place;
		if (!FindTile(key, found, place)) {
			return false;
		}
		const std::shared_ptr<const CookedTile> tile = TileAt(found);
		if (!tile) {
			return false;
		}
		const i32 index = TilePageIndex(tile->header.tilePages, place.x, place.z, key);
		if (index < 0 || static_cast<size_t>(index) >= tile->entries.size()) {
			return false;
		}
		const CookedPageEntry& entry = tile->entries[static_cast<size_t>(index)];
		return ReadRange(tile->payload, entry.offset, headOnly ? entry.headSize : entry.size, key, headOnly, out);
	}

} // namespace Shalltear::TerrainImpl
