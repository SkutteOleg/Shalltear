#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "TerrainToolsAPI.h"

#include <span>

namespace Shalltear::TerrainTools {

	using TerrainImpl::PageNode;

	inline constexpr u32 MAX_TILE_PATCH_LEVELS = 6;

	// origin in sample coordinates of the grid's level
	template <typename T>
	struct Grid {
		i32 x = 0;
		i32 z = 0;
		u32 width = 0;
		u32 height = 0;
		u32 channels = 1;
		Vector<T> values{GetMemoryResource(MemTag::Editor)};

		void Reset(i32 originX, i32 originZ, u32 gridWidth, u32 gridHeight, u32 gridChannels = 1) {
			x = originX;
			z = originZ;
			width = gridWidth;
			height = gridHeight;
			channels = gridChannels;
			values.assign(static_cast<size_t>(width) * height * channels, T{});
		}

		T* At(i32 sampleX, i32 sampleZ) {
			return values.data() + (static_cast<size_t>(sampleZ - z) * width + static_cast<size_t>(sampleX - x)) * channels;
		}

		const T* At(i32 sampleX, i32 sampleZ) const {
			return values.data() + (static_cast<size_t>(sampleZ - z) * width + static_cast<size_t>(sampleX - x)) * channels;
		}

		bool Covers(i32 firstX, i32 firstZ, i32 lastX, i32 lastZ) const {
			return firstX >= x && firstZ >= z && lastX < x + static_cast<i32>(width) && lastZ < z + static_cast<i32>(height);
		}
	};

	// levels[P] = patches of 32 << P cells, rows 1st
	struct TilePatches {
		u32 tilePages = 0;
		u32 levelCount = 0;
		Vector<PageNode> levels[MAX_TILE_PATCH_LEVELS] = {
			Vector<PageNode>{GetMemoryResource(MemTag::Editor)}, Vector<PageNode>{GetMemoryResource(MemTag::Editor)},
			Vector<PageNode>{GetMemoryResource(MemTag::Editor)}, Vector<PageNode>{GetMemoryResource(MemTag::Editor)},
			Vector<PageNode>{GetMemoryResource(MemTag::Editor)}, Vector<PageNode>{GetMemoryResource(MemTag::Editor)}};
	};

	// fine must cover out's rectangle doubled
	SHALLTEAR_TERRAINTOOLS_API void DecimateHeights(const Grid<u16>& fine, Grid<u16>& out);

	// out = 257 * 257 samples, level0 must cover the page
	SHALLTEAR_TERRAINTOOLS_API void ExtractPageHeights(const Grid<u16>& level0, u32 level, i32 pageX, i32 pageZ, std::span<u16> out);

	SHALLTEAR_TERRAINTOOLS_API void DeriveTilePatches(std::span<const u16> heights, u32 tilePages, TilePatches& out);

	// tile-local samples. Patches outside rect must already match heights
	// rough: node errors at least the exact ones, exact bounds
	SHALLTEAR_TERRAINTOOLS_API void UpdateTilePatches(std::span<const u16> heights, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ, TilePatches& patches,
													  bool rough = false);

	// pageX/pageZ inside the tile at the page's level, out = 85 nodes
	SHALLTEAR_TERRAINTOOLS_API void GetPageNodes(const TilePatches& patches, u32 level, u32 pageX, u32 pageZ, std::span<PageNode> out);

	// children in z then x order (null = no tile)
	SHALLTEAR_TERRAINTOOLS_API void ComposeParentHeights(const u16* const childHeights[4], std::span<u16> out);

	// heights = the parent's 257 * 257 samples, out = 85 nodes
	SHALLTEAR_TERRAINTOOLS_API void DeriveParentNodes(std::span<const u16> heights, const u16* const childHeights[4],
													  const PageNode* const childNodes[4], std::span<PageNode> out);

	// out = normal x/z bytes, heights must cover out + 1 sample around
	SHALLTEAR_TERRAINTOOLS_API void DeriveNormals(const Grid<u16>& heights, f32 cell, f32 heightStep, Grid<u8>& out);

	// fine must cover out's rectangle doubled + 1 sample around
	SHALLTEAR_TERRAINTOOLS_API void DownsampleNormals(const Grid<u8>& fine, Grid<u8>& out);
	SHALLTEAR_TERRAINTOOLS_API void DownsamplePlane(const Grid<u8>& fine, Grid<u8>& out);

	// largest sums 1st, NO_LAYER past the returned count
	SHALLTEAR_TERRAINTOOLS_API u32 PickPalette(std::span<const u64> layerSums, std::span<u8> outPalette);

	// kept[i] = weights of palette entry i or null
	// out = entries first..first + 3, scaled to sum to coverage
	SHALLTEAR_TERRAINTOOLS_API void PackWeights(std::span<const Grid<u8>* const> kept, const Grid<u8>& coverage, u32 first, Grid<u8>& out);

	// planes[i] = level 0 weights of layers[i], holes may be empty
	SHALLTEAR_TERRAINTOOLS_API void DeriveSurfaceMap(std::span<const Grid<u8>* const> planes, std::span<const u8> layers, const Grid<u8>& holes,
													 Grid<u8>& out);

	// 2 by 2 box, side halved rounding down
	SHALLTEAR_TERRAINTOOLS_API void BoxMip(std::span<const u8> source, u32 sourceSide, u32 channels, bool normals, Vector<u8>& out);

	// RGBA texels, coarse rectangle's last row and column included
	SHALLTEAR_TERRAINTOOLS_API void BoxMipRect(const u8* fine, u32 fineSide, u8* coarse, u32 coarseSide, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ,
											   bool normals);

} // namespace Shalltear::TerrainTools
