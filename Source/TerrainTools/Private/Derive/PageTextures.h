#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Derive/Derive.h"
#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "TerrainToolsAPI.h"

#include <span>

namespace Shalltear::TerrainTools {

	// last row and column included
	struct SampleRect {
		i32 firstX = 0;
		i32 firstZ = 0;
		i32 lastX = 0;
		i32 lastZ = 0;
	};

	SHALLTEAR_TERRAINTOOLS_API SampleRect PageNormalHeights(u32 level, i32 pageX, i32 pageZ);

	// rect in level's texels, global
	SHALLTEAR_TERRAINTOOLS_API SampleRect NormalsRectHeights(u32 level, const SampleRect& rect);
	// heights must cover NormalsRectHeights, out: 2 channels over rect
	SHALLTEAR_TERRAINTOOLS_API void DeriveNormalsRect(const Grid<u16>& heights, u32 level, const SampleRect& rect, f32 spacing, f32 heightStep,
													  Grid<u8>& out);

	// out: PAGE_TEXELS a side at page's level, 2 channels
	SHALLTEAR_TERRAINTOOLS_API void DerivePageNormals(const Grid<u16>& heights, u32 level, i32 pageX, i32 pageZ, f32 spacing, f32 heightStep,
													  Grid<u8>& out);

	SHALLTEAR_TERRAINTOOLS_API void ResetPageTexels(u32 level, i32 pageX, i32 pageZ, u32 channels, Grid<u8>& out);

	SHALLTEAR_TERRAINTOOLS_API void ResetParentInput(const Grid<u8>& out, Grid<u8>& fine);

	SHALLTEAR_TERRAINTOOLS_API void ExtendWritten(Grid<u8>& grid, Vector<u8>& written);
	SHALLTEAR_TERRAINTOOLS_API void ExtendWritten(Grid<u16>& grid, Vector<u8>& written);

	// texels: PAGE_TEXELS a side, 2 channels for normals, else 4
	SHALLTEAR_TERRAINTOOLS_API void BuildTextureChain(std::span<const u8> texels, u32 channels, bool normals, Vector<u8>& out);

	// chain from BuildTextureChain, texels over rect's mip 0 texels in rows
	SHALLTEAR_TERRAINTOOLS_API void UpdateTextureChain(Vector<u8>& chain, std::span<const u8> texels, u32 channels, bool normals,
													   const TerrainImpl::PageRect& rect);

	SHALLTEAR_TERRAINTOOLS_API SampleRect PageWeightSamples(u32 level, i32 pageX, i32 pageZ);

	// level0 over PageWeightSamples, out at page's level
	SHALLTEAR_TERRAINTOOLS_API void LevelPlane(const Grid<u8>& level0, u32 level, i32 pageX, i32 pageZ, Grid<u8>& out);

	// planes at page's level
	SHALLTEAR_TERRAINTOOLS_API void PackPageWeights(std::span<const Grid<u8>* const> planes, std::span<const u16> layers, const Grid<u8>& coverage,
													TerrainImpl::PageData& out, Grid<u8>* outTexels = nullptr, Grid<u8>* outWide = nullptr);

	// planes over PageWeightSamples
	SHALLTEAR_TERRAINTOOLS_API void DerivePageWeights(std::span<const Grid<u8>* const> planes, std::span<const u16> layers, const Grid<u8>& holes, u32 level,
													  i32 pageX, i32 pageZ, TerrainImpl::PageData& out, Grid<u8>* outTexels = nullptr,
													  Grid<u8>* outWide = nullptr);

	SHALLTEAR_TERRAINTOOLS_API void UnpackWeights(const u8 palette[TerrainImpl::PALETTE_SIZE], const Grid<u8>& texels, const Grid<u8>& wide,
												  Vector<u16>& outLayers, Vector<Grid<u8>>& outPlanes);

} // namespace Shalltear::TerrainTools
