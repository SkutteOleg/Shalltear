#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "TerrainToolsAPI.h"

#include <array>
#include <span>

namespace Shalltear::TerrainTools {

	inline constexpr u16 TILE_FILE_VERSION = 1;
	inline constexpr u32 TILE_HEADER_BYTES = 24;
	inline constexpr u32 TILE_PLANE_BLOCK = 32;
	inline constexpr u32 TILE_TREE_BYTES = 12;

	struct TileHeader {
		u16 version = 0;
		u16 tilePages = 0;
		i32 x = 0;
		i32 z = 0;
		u32 flags = 0;
		u32 chunkCount = 0;
	};

	struct TileLayerWeights {
		u16 layer = 0;
		Vector<u8> weights{GetMemoryResource(MemTag::Editor)};
	};

	struct TileDetailDensity {
		u16 kind = 0;
		Vector<u8> density{GetMemoryResource(MemTag::Editor)};
	};

	// place in 1/65536 of tile side, scale 2^((b-128)/64)
	struct TileTree {
		u16 kind = 0;
		u16 x = 0;
		u16 z = 0;
		u8 angle = 0;
		u8 width = 128;
		u8 height = 128;
		u8 tint[3] = {255, 255, 255};
	};

	struct TileChunk {
		std::array<char, 4> tag{};
		u16 version = 0;
		u16 index = 0;
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
	};

	struct TileData {
		u32 tilePages = 4;
		i32 x = 0;
		i32 z = 0;
		u32 flags = 0;
		// rows 1st
		Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
		// sorted by layer, 1 byte per sample
		Vector<TileLayerWeights> weights{GetMemoryResource(MemTag::Editor)};
		// empty or 0/255 per sample
		Vector<u8> holes{GetMemoryResource(MemTag::Editor)};
		// sorted by kind, 1 byte per sample
		Vector<TileDetailDensity> details{GetMemoryResource(MemTag::Editor)};
		Vector<TileTree> trees{GetMemoryResource(MemTag::Editor)};
		// written back as read
		Vector<TileChunk> unknown{GetMemoryResource(MemTag::Editor)};

		u32 GetSide() const { return TerrainImpl::TileSamples(tilePages); }
	};

	SHALLTEAR_TERRAINTOOLS_API void MakeFlatTile(TileData& tile, u32 tilePages, i32 x, i32 z, u16 sample);

	SHALLTEAR_TERRAINTOOLS_API bool DecodeTileHeader(std::span<const u8> bytes, TileHeader& out);
	SHALLTEAR_TERRAINTOOLS_API bool DecodeTile(std::span<const u8> bytes, TileData& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API u64 GetTileDecodeCount();
	SHALLTEAR_TERRAINTOOLS_API void EncodeTile(const TileData& tile, Vector<u8>& out);

	SHALLTEAR_TERRAINTOOLS_API bool LoadTileHeader(const Path& physicalPath, TileHeader& out);
	SHALLTEAR_TERRAINTOOLS_API bool LoadTile(const Path& physicalPath, TileData& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool SaveTile(const Path& physicalPath, const TileData& tile, str& outError);
	// heights set to sample, other chunks kept
	SHALLTEAR_TERRAINTOOLS_API bool FlattenTileFile(const Path& physicalPath, u16 sample, str& outError);

	// zero planes dropped, a lone full 1st layer left implicit
	SHALLTEAR_TERRAINTOOLS_API void NormalizeTileLayers(Vector<TileLayerWeights>& weights);
	// map[old layer] = new or -1, removed weight given to kept layers
	SHALLTEAR_TERRAINTOOLS_API void RemapTileLayers(Vector<TileLayerWeights>& weights, std::span<const i32> map, size_t samples);
	SHALLTEAR_TERRAINTOOLS_API bool RemapTileFileLayers(const Path& physicalPath, std::span<const i32> map, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool ClearTileFileDetails(const Path& physicalPath, u16 kind, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool ClearTileFileTrees(const Path& physicalPath, u16 kind, str& outError);

	// upper = tile at x + 1 (alongX) or z + 1
	SHALLTEAR_TERRAINTOOLS_API bool ReconcileSharedEdge(const TileData& lower, TileData& upper, bool alongX);

} // namespace Shalltear::TerrainTools
