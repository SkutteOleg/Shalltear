#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Derive/Derive.h"
#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "TerrainToolsAPI.h"
#include "Tiles/TileFile.h"

#include <span>

namespace Shalltear::TerrainTools {

	class TileReader;

	SHALLTEAR_TERRAINTOOLS_API str TileFileNameOf(i32 x, i32 z);
	SHALLTEAR_TERRAINTOOLS_API bool HasNeighborTile(const TileReader& reader, i32 x, i32 z);
	SHALLTEAR_TERRAINTOOLS_API bool MakeNeighborTile(TileReader& reader, i32 x, i32 z, u16 flat, bool fill, TileData& out, str& outError);

	SHALLTEAR_TERRAINTOOLS_API void GridTilesCovering(const TerrainImpl::TerrainGrid& old, std::span<const TerrainImpl::TileCoord> tiles,
													  const TerrainImpl::TerrainGrid& grid, Vector<TerrainImpl::TileCoord>& out);
	SHALLTEAR_TERRAINTOOLS_API bool ResampleGridTile(TileReader& old, const TerrainImpl::TerrainGrid& grid, i32 x, i32 z, TileData& out, str& outError);

	SHALLTEAR_TERRAINTOOLS_API bool MixWeights(std::span<const u8> imported, std::span<const u32> importedPlanes, std::span<const u8> before, std::span<u8> after);
	SHALLTEAR_TERRAINTOOLS_API bool AssignTileWeights(TileData& tile, std::span<const u16> layers, const Grid<u8>& values);

} // namespace Shalltear::TerrainTools
