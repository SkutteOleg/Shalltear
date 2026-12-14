#pragma once

#include "Shalltear/Terrain/TerrainTileAsset.h"

namespace Shalltear::TerrainImpl {

	struct TileAssetAccess {
		static void SetPlace(TerrainTileAsset& asset, i32 x, i32 z, u32 tilePages) {
			asset._x = x;
			asset._z = z;
			asset._tilePages = tilePages;
		}
	};

} // namespace Shalltear::TerrainImpl
