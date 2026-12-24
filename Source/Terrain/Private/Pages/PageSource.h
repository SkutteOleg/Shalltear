#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"

#include <algorithm>
#include <cmath>
#include <span>

// inline only (no Terrain link in TerrainTools)
namespace Shalltear::TerrainImpl {

	inline constexpr u32 PAGE_FLAG_HOLES = 1u << 0;
	inline constexpr u32 PAGE_FLAG_WIDE_WEIGHTS = 1u << 1;
	inline constexpr u8 EDIT_HEIGHTS = 1u << 0;
	inline constexpr u8 EDIT_WEIGHTS = 1u << 1;
	inline constexpr u8 EDIT_DETAILS = 1u << 2;
	inline constexpr u8 EDIT_TREES = 1u << 3;

	struct TileCoord {
		i32 x = 0;
		i32 z = 0;
	};

	struct PageFormats {
		RHI::Format normals = RHI::Format::RGBA8Unorm;
		RHI::Format weights = RHI::Format::RGBA8Unorm;

		bool operator==(const PageFormats&) const = default;
	};

	struct PageData {
		PageKey key;
		u32 flags = 0;
		u64 editSerial = 0;
		u8 palette[PALETTE_SIZE] = {NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER};
		PageNode nodes[PAGE_NODE_COUNT];
		Vector<u16> heights{GetMemoryResource(MemTag::Scene)};
		// level 0 only, 1 byte per cell
		Vector<u8> surface{GetMemoryResource(MemTag::Scene)};
		// RGBA8 mips, PAGE_TEXTURE_BYTES or empty
		Vector<u8> normals{GetMemoryResource(MemTag::Scene)};
		Vector<u8> weights{GetMemoryResource(MemTag::Scene)};
		Vector<u8> wide{GetMemoryResource(MemTag::Scene)};
	};

	// level 0 only, PAGE_SAMPLE_COUNT bytes per kind, 0 in holes
	struct PageDetailPlane {
		u16 kind = 0;
		Vector<u8> density{GetMemoryResource(MemTag::Scene)};
	};

	// place in 1/65536 of tile side, y terrain-local (cooked record)
	struct PageTree {
		u16 kind = 0;
		u16 x = 0;
		u16 z = 0;
		u8 angle = 0;
		u8 width = 128;
		u8 height = 128;
		u8 tint[3] = {255, 255, 255};
		f32 y = 0.0f;
	};
	static_assert(sizeof(PageTree) == 16);

	// 0.25-3.96, 128 = 1
	inline f32 TreeScaleOf(u8 value) {
		return std::exp2((static_cast<f32>(value) - 128.0f) / 64.0f);
	}

	inline u8 TreeScaleByte(f32 scale) {
		const f32 value = std::log2(std::max(scale, 1e-6f)) * 64.0f + 128.0f;
		return static_cast<u8>(std::clamp(std::lround(value), 0l, 255l));
	}

	// level 0 samples, last row and column included
	struct PageEdit {
		i32 firstX = 0;
		i32 firstZ = 0;
		i32 lastX = -1;
		i32 lastZ = -1;
		u8 planes = 0;
		bool final = false;
	};

	// page-local, last row and column included
	struct PageRect {
		i32 firstX = 0;
		i32 firstZ = 0;
		i32 lastX = -1;
		i32 lastZ = -1;

		bool IsEmpty() const { return firstX > lastX || firstZ > lastZ; }
	};

	struct PagePatch {
		// in samples, PAGE_SAMPLES a side
		PageRect heights;
		// mip 0 texels
		PageRect normals;
		PageRect weights;
		bool whole = false;
	};

	class IPageSource {
	public:
		virtual ~IPageSource() = default;

		virtual const TerrainGrid& GetGrid() const = 0;

		// sorted by z then x
		virtual std::span<const TileCoord> GetTiles() const = 0;

		// must be safe from several jobs at once and resize out's vectors
		virtual bool Read(PageKey key, PageData& out) = 0;

		// level 0 keys only, same threading as Read
		virtual bool ReadDetails(PageKey key, Vector<PageDetailPlane>& out) {
			(void)key;
			out.clear();
			return true;
		}
		// level 0 keys only, tile's order kept
		virtual bool ReadTrees(PageKey key, Vector<PageTree>& out) {
			(void)key;
			out.clear();
			return true;
		}
		// failed page retried on a new value
		virtual u64 GetRevision(PageKey key) const {
			(void)key;
			return 0;
		}

		// no read started before this is true
		virtual bool IsReady() const { return true; }

		// called on main thread, ahead of key's read on a job
		virtual void Prepare(PageKey key) { (void)key; }

		// after false, a read may leave out's textures empty
		virtual void WantTextures(bool wanted) { (void)wanted; }

		virtual PageFormats GetTextureFormats() const { return PageFormats{}; }

		virtual void Update() {}

		virtual bool IsEditable() const { return false; }

		virtual u64 GetEditSerial() const { return 0; }

		virtual bool ListEdits(u64 since, Vector<PageEdit>& out) const {
			(void)since;
			out.clear();
			return true;
		}

		virtual bool Patch(PageKey key, const PageEdit& edit, PageData& page, PagePatch& out) {
			(void)key;
			(void)edit;
			(void)page;
			(void)out;
			return false;
		}
	};

	inline u32 TopLevelOf(std::span<const TileCoord> tiles, u32 tilePages) {
		if (tiles.empty()) {
			return 0;
		}
		i32 minX = tiles[0].x;
		i32 maxX = tiles[0].x;
		i32 minZ = tiles[0].z;
		i32 maxZ = tiles[0].z;
		for (const TileCoord& tile : tiles) {
			minX = std::min(minX, tile.x);
			maxX = std::max(maxX, tile.x);
			minZ = std::min(minZ, tile.z);
			maxZ = std::max(maxZ, tile.z);
		}
		const i32 pages = static_cast<i32>(tilePages);
		const i32 firstX = minX * pages;
		const i32 firstZ = minZ * pages;
		const i32 lastX = (maxX + 1) * pages - 1;
		const i32 lastZ = (maxZ + 1) * pages - 1;
		for (u32 level = 0; level < MAX_PAGE_LEVELS; ++level) {
			if ((lastX >> level) - (firstX >> level) <= 1 && (lastZ >> level) - (firstZ >> level) <= 1) {
				return level;
			}
		}
		return MAX_PAGE_LEVELS - 1;
	}

	// far pages up to topLevel, sorted by level, then z, then x
	inline void ListFarPages(std::span<const TileCoord> tiles, u32 tilePages, u32 topLevel, Vector<PageKey>& out) {
		out.clear();
		const u32 tileLevels = TileLevelCount(tilePages);
		for (u32 level = tileLevels; level <= topLevel; ++level) {
			const u32 shift = level - (tileLevels - 1);
			for (const TileCoord& tile : tiles) {
				out.push_back(PageKey{tile.x >> shift, tile.z >> shift, static_cast<u8>(level)});
			}
		}
		const auto before = [](const PageKey& a, const PageKey& b) {
			if (a.level != b.level) {
				return a.level < b.level;
			}
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		};
		std::sort(out.begin(), out.end(), before);
		out.erase(std::unique(out.begin(), out.end()), out.end());
	}

} // namespace Shalltear::TerrainImpl
