#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"

#include <span>

// inline only (no Terrain link in TerrainTools)
namespace Shalltear::TerrainImpl {

	inline constexpr u32 PAGE_FLAG_HOLES = 1u << 0;
	inline constexpr u32 PAGE_FLAG_WIDE_WEIGHTS = 1u << 1;

	struct TileCoord {
		i32 x = 0;
		i32 z = 0;
	};

	struct PageData {
		PageKey key;
		u32 flags = 0;
		u8 palette[PALETTE_SIZE] = {NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER};
		PageNode nodes[PAGE_NODE_COUNT];
		Vector<u16> heights{GetMemoryResource(MemTag::Scene)};
		// level 0 only, 1 byte per cell
		Vector<u8> surface{GetMemoryResource(MemTag::Scene)};
	};

	class IPageSource {
	public:
		virtual ~IPageSource() = default;

		virtual const TerrainGrid& GetGrid() const = 0;

		// sorted by z then x
		virtual std::span<const TileCoord> GetTiles() const = 0;

		// must be safe from several jobs at once and resize out's vectors
		virtual bool Read(PageKey key, PageData& out) = 0;

		// failed page retried on a new value
		virtual u64 GetRevision(PageKey key) const {
			(void)key;
			return 0;
		}
	};

} // namespace Shalltear::TerrainImpl
