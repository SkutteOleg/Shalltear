#pragma once

#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"

#include <cstddef>

// must match TerrainVertex.hlsli
namespace Shalltear::TerrainImpl {

	inline constexpr u32 GRID_SIDE = PATCH_CELLS + 3;
	inline constexpr u32 GRID_INDEX_COUNT = (GRID_SIDE - 1) * (GRID_SIDE - 1) * 6;
	inline constexpr u64 HEIGHT_RANGE = 132352;
	inline constexpr u32 PATCH_ANCESTORS = 8;
	inline constexpr u16 NO_NODE_ERROR = 0xFFFF;
	inline constexpr u32 FLAG_ORTHOGRAPHIC = 1;
	inline constexpr u32 DEBUG_VIEW_SHIFT = 4;
	inline constexpr u32 NO_PAGE_DATA = ~0u;
	inline constexpr u32 PAGE_RECORD_WIDE = 1u << 2;
	inline constexpr u32 PAGE_RECORD_HOLES = 1u << 3;

	struct GPUTerrainPush {
		u64 patches = 0;
		u64 pages = 0;
		u64 layers = 0;
		f32 spacing = 1.0f;
		f32 heightStep = 1.0f;
		Vec3 relativeViewpoint{};
		f32 heightBase = 0.0f;
		f32 fullDistance = 256.0f;
		f32 errorScale = 1.0f;
		f32 layerDistance = 0.0f;
		f32 heightTransition = 0.0f;
		u32 value = 0;
		u32 drawLayers = 0;
		u32 flags = 0;
		f32 cellScale = 1.0f;
	};
	static_assert(sizeof(GPUTerrainPush) == 80);
	static_assert(offsetof(GPUTerrainPush, relativeViewpoint) == 32 && offsetof(GPUTerrainPush, value) == 64);

	struct GPUTerrainPatch {
		Vec3 relativeOrigin{};
		u32 page = 0;
		// packed x:12, z:12, level:8 bits, low to high
		u32 cell = 0;
		f32 skirt = 0.0f;
		// height steps, parent 1st
		u16 errors[PATCH_ANCESTORS] = {};
	};
	static_assert(sizeof(GPUTerrainPatch) == 40);

	struct GPUTerrainLayer {
		// repeats per meter in x/z, then their phases at camera
		Vec4 tiling{};
		// rgb, then normal scale
		Vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
		// linear color, then mask smoothness
		Vec4 average{1.0f, 1.0f, 1.0f, 1.0f};
		// metallic, smoothness, height bias, flags
		Vec4 surface{};
		// y phase at camera
		Vec4 vertical{};
	};
	static_assert(sizeof(GPUTerrainLayer) == 80);

	struct GPUTerrainPage {
		u64 heights = 0;
		u32 parent = 0;
		// level in high half, quadrant in bits 0 (x) and 1 (z)
		u32 flags = 0;
		// slot of textures read, an ancestor's for a page without textures
		u32 dataSlice = NO_PAGE_DATA;
		// cell in dataSlice = offset + cell * scale
		f32 dataScale = 1.0f;
		f32 dataOffsetX = 0.0f;
		f32 dataOffsetZ = 0.0f;
		f32 arrival = 1.0f;
		u32 palette = 0;
		u32 widePalette = 0;
		u32 reserved = 0;
	};
	static_assert(sizeof(GPUTerrainPage) == 48);
	static_assert((PAGE_SAMPLE_COUNT + 1) * 2 <= HEIGHT_RANGE && HEIGHT_RANGE % 256 == 0);

} // namespace Shalltear::TerrainImpl
