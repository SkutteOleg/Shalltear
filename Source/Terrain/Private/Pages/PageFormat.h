#pragma once

#include "Shalltear/Core/Types.h"

// inline only (TerrainTools includes it, doesn't link Terrain)
namespace Shalltear::TerrainImpl {

	inline constexpr u32 PAGE_CELLS = 256;
	inline constexpr u32 PAGE_SAMPLES = PAGE_CELLS + 1;
	inline constexpr u32 PAGE_SAMPLE_COUNT = PAGE_SAMPLES * PAGE_SAMPLES;
	inline constexpr u32 PATCH_CELLS = 32;
	inline constexpr u32 NODE_DEPTHS = 4;
	inline constexpr u32 PAGE_NODE_COUNT = 85;
	inline constexpr u32 MAX_TILE_PAGES = 4;
	inline constexpr u32 PALETTE_SIZE = 8;
	inline constexpr u8 NO_LAYER = 255;
	inline constexpr u32 MAX_PAGE_LEVELS = 16;
	inline constexpr u32 PAGE_TEXELS = 272;
	// vertex v is texel v + PAGE_BORDER
	inline constexpr u32 PAGE_BORDER = 7;
	inline constexpr u32 PAGE_MIPS = 9;

	struct TerrainGrid {
		f32 spacing = 1.0f;
		f32 heightBase = -128.0f;
		f32 heightStep = 1.0f / 128.0f;
		u32 tilePages = 4;
	};

	struct PageKey {
		i32 x = 0;
		i32 z = 0;
		u8 level = 0;

		constexpr bool operator==(const PageKey& other) const { return x == other.x && z == other.z && level == other.level; }
	};

	struct PageNode {
		u16 lowest = 0xFFFF;
		u16 highest = 0;
		// level 0 height steps, rounded up
		u16 error = 0;

		constexpr bool IsEmpty() const { return lowest > highest; }
	};

	// depth 0 = whole page, depth 3 = 8x8 patches
	constexpr u32 NodeFirst(u32 depth) {
		return ((1u << (2 * depth)) - 1) / 3;
	}

	constexpr u32 NodeIndex(u32 depth, u32 x, u32 z) {
		return NodeFirst(depth) + (z << depth) + x;
	}

	constexpr u32 TileLevelCount(u32 tilePages) {
		if (tilePages >= 4) {
			return 3;
		}
		return tilePages == 2 ? 2u : 1u;
	}

	constexpr u32 TileSamples(u32 tilePages) {
		return PAGE_CELLS * tilePages + 1;
	}

	constexpr u32 PageMipSide(u32 mip) {
		return (PAGE_TEXELS >> mip) > 0 ? PAGE_TEXELS >> mip : 1u;
	}

	// in RGBA8 bytes
	constexpr size_t PageMipOffset(u32 mip) {
		size_t bytes = 0;
		for (u32 at = 0; at < mip; ++at) {
			bytes += static_cast<size_t>(PageMipSide(at)) * PageMipSide(at) * 4;
		}
		return bytes;
	}

	inline constexpr size_t PAGE_TEXTURE_BYTES = PageMipOffset(PAGE_MIPS);
	static_assert(PAGE_TEXTURE_BYTES == 394536);

	// split on h10-h01 diagonal, must match physics backend's height field
	constexpr f32 CellHeight(f32 h00, f32 h10, f32 h01, f32 h11, f32 tx, f32 tz) {
		if (tx + tz <= 1.0f) {
			return h00 + (h10 - h00) * tx + (h01 - h00) * tz;
		}
		return h11 + (h01 - h11) * (1.0f - tx) + (h10 - h11) * (1.0f - tz);
	}

} // namespace Shalltear::TerrainImpl
