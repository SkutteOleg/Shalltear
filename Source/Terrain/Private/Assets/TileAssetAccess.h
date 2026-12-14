#pragma once

#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include <memory>

namespace Shalltear::TerrainImpl {

	struct CookedTile;
	struct CookedTerrain;
	struct LayerPack;

	struct TileAssetAccess {
		static void SetPlace(TerrainTileAsset& asset, i32 x, i32 z, u32 tilePages) {
			asset._x = x;
			asset._z = z;
			asset._tilePages = tilePages;
		}

		static std::shared_ptr<const CookedTile> GetCooked(const TerrainTileAsset& asset) { return asset._cooked; }
	};

	struct TerrainAssetAccess {
		static std::shared_ptr<const CookedTerrain> GetCooked(const TerrainAsset& asset) { return asset._cooked; }
		static u64 GetLayoutRevision(const TerrainAsset& asset) { return asset._layoutRevision; }
	};

	struct LayerAccess {
		static std::shared_ptr<const LayerPack> GetCooked(const TerrainLayer& layer) { return layer._cooked; }
	};

} // namespace Shalltear::TerrainImpl
