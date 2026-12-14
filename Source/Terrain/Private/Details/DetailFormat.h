#pragma once

#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"

#include <cstddef>

// must match TerrainDetail.hlsli
namespace Shalltear::TerrainImpl {

	inline constexpr u32 DETAIL_PATCH_CELLS = 32;
	inline constexpr u32 DETAIL_PATCHES_PER_PAGE = PAGE_CELLS / DETAIL_PATCH_CELLS;
	inline constexpr u32 DETAIL_CHUNK = 256;
	// place units per cell (32 cells in 16 bits)
	inline constexpr u32 DETAIL_PLACE_STEPS = 2048;
	inline constexpr f32 DETAIL_SLOPE_SCALE = 32.0f;
	inline constexpr u32 MAX_DETAIL_KINDS = 32;
	inline constexpr u32 MAX_DETAILS_PER_CELL = 64;
	inline constexpr u8 DETAIL_FLAG_EMPTY = 1;
	inline constexpr u32 GRASS_VERTEX_COUNT = 12;
	inline constexpr u32 MAX_DETAIL_MESH_INDICES = 768;

	static_assert(PAGE_CELLS % DETAIL_PATCH_CELLS == 0);
	static_assert(DETAIL_PATCH_CELLS * DETAIL_PLACE_STEPS == 65536);

	struct GPUDetailInstance {
		u16 x = 0;
		u16 z = 0;
		// terrain-local meters
		f32 y = 0.0f;
		u8 angle = 0;
		u8 width = 0;
		u8 tall = 0;
		u8 tint = 0;
		u8 threshold = 0;
		i8 slopeX = 0;
		i8 slopeZ = 0;
		u8 flags = 0;
	};
	static_assert(sizeof(GPUDetailInstance) == 16);

	// chunk list entry: pool chunk in low bits, patch record above
	inline constexpr u32 DETAIL_ENTRY_CHUNK_BITS = 20;
	inline constexpr u32 MAX_DETAIL_RECORDS = 1u << (32 - DETAIL_ENTRY_CHUNK_BITS);

	struct GPUDetailPatch {
		Vec3 relativeOrigin{};
		u32 reserved = 0;
	};
	static_assert(sizeof(GPUDetailPatch) == 16);

	struct GPUDetailPush {
		u64 instances = 0;
		u64 entries = 0;
		u64 records = 0;
		u64 vertices = 0;
		u64 indices = 0;
		f32 spacing = 1.0f;
		f32 fadeStart = 48.0f;
		Vec3 relativeViewpoint{};
		f32 fadeEnd = 80.0f;
		f32 densityScale = 1.0f;
		f32 windSpeed = 0.5f;
		f32 windSize = 0.5f;
		f32 windBending = 0.5f;
		Vec3 windTint{1.0f, 1.0f, 1.0f};
		u32 drawLayers = 0;
		u32 firstIndex = 0;
		u32 flags = 0;
	};
	static_assert(sizeof(GPUDetailPush) == 104);
	static_assert(offsetof(GPUDetailPush, relativeViewpoint) == 48 && offsetof(GPUDetailPush, windTint) == 80);

} // namespace Shalltear::TerrainImpl
