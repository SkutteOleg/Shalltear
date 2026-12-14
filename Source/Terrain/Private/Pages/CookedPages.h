#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Graphics/TextureFamily.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"

#include <algorithm>
#include <cstring>
#include <span>

// inline only (no Terrain link in TerrainTools)
namespace Shalltear::TerrainImpl {

	inline constexpr u16 COOKED_TILE_VERSION = 1;
	inline constexpr u16 COOKED_FAR_VERSION = 1;
	inline constexpr u32 COOKED_NODES_BYTES = 512;
	inline constexpr u32 COOKED_HEIGHTS_BYTES = (PAGE_SAMPLE_COUNT * 2 + 3) & ~3u;

	struct CookedPageHead {
		u32 flags = 0;
		u8 palette[PALETTE_SIZE] = {NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER, NO_LAYER};
		u16 lowest = 0;
		u16 highest = 0;
		u32 runsSize = 0;
		u32 normalsSize = 0;
		u32 weightsSize = 0;
		u32 wideSize = 0;
	};
	static_assert(sizeof(CookedPageHead) == 32);

	struct CookedPageEntry {
		u32 offset = 0;
		u32 size = 0;
		u32 headSize = 0;
		u32 flags = 0;
		u32 detailOffset = 0;
		u32 detailSize = 0;
		u32 treeOffset = 0;
		u32 treeSize = 0;
	};
	static_assert(sizeof(CookedPageEntry) == 32);

	struct CookedTileHeader {
		u16 recordVersion = COOKED_TILE_VERSION;
		u16 tilePages = 0;
		i32 x = 0;
		i32 z = 0;
		u32 flags = 0;
		u32 pageCount = 0;
	};
	static_assert(sizeof(CookedTileHeader) == 20);

	struct CookedFarEntry {
		u8 level = 0;
		u8 unused[3] = {};
		i32 x = 0;
		i32 z = 0;
		u32 unused2 = 0;
		u64 offset = 0;
		u32 size = 0;
		u32 headSize = 0;
	};
	static_assert(sizeof(CookedFarEntry) == 32);

	inline PageFormats PageFormatsFor(TextureFamily family) {
		if (family == TextureFamily::Mobile) {
			return PageFormats{RHI::Format::ASTC4x4Unorm, RHI::Format::ASTC4x4Unorm};
		}
		return PageFormats{RHI::Format::BC5Unorm, RHI::Format::BC7Unorm};
	}

	inline u64 PageTextureBytes(RHI::Format format) {
		if (format == RHI::Format::RGBA8Unorm) {
			return PAGE_TEXTURE_BYTES;
		}
		u64 bytes = 0;
		for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
			const i32 side = static_cast<i32>(PageMipSide(mip));
			bytes += RHI::FormatLevelBytes(format, Vec2I(side, side));
		}
		return bytes;
	}

	inline u64 PageMipBytesAt(RHI::Format format, u32 mip) {
		const i32 side = static_cast<i32>(PageMipSide(mip));
		return format == RHI::Format::RGBA8Unorm ? static_cast<u64>(side) * static_cast<u64>(side) * 4 : RHI::FormatLevelBytes(format, Vec2I(side, side));
	}

	inline u64 PageMipOffsetAt(RHI::Format format, u32 mip) {
		u64 offset = 0;
		for (u32 at = 0; at < mip; ++at) {
			offset += PageMipBytesAt(format, at);
		}
		return offset;
	}

	inline u32 TilePageCount(u32 tilePages) {
		u32 count = 0;
		for (u32 level = 0; level < TileLevelCount(tilePages); ++level) {
			const u32 side = tilePages >> level;
			count += side * side;
		}
		return count;
	}

	// level 0 by rows, then levels 1 and 2, -1 outside tile
	inline i32 TilePageIndex(u32 tilePages, i32 tileX, i32 tileZ, PageKey key) {
		if (key.level >= TileLevelCount(tilePages)) {
			return -1;
		}
		u32 first = 0;
		for (u32 level = 0; level < key.level; ++level) {
			const u32 side = tilePages >> level;
			first += side * side;
		}
		const i32 side = static_cast<i32>(tilePages >> key.level);
		const i32 column = key.x - tileX * side;
		const i32 row = key.z - tileZ * side;
		if (column < 0 || row < 0 || column >= side || row >= side) {
			return -1;
		}
		return static_cast<i32>(first) + row * side + column;
	}

	inline PageKey TilePageKey(u32 tilePages, i32 tileX, i32 tileZ, u32 index) {
		for (u32 level = 0; level < TileLevelCount(tilePages); ++level) {
			const u32 side = tilePages >> level;
			if (index < side * side) {
				return PageKey{tileX * static_cast<i32>(side) + static_cast<i32>(index % side), tileZ * static_cast<i32>(side) + static_cast<i32>(index / side),
							   static_cast<u8>(level)};
			}
			index -= side * side;
		}
		return PageKey{};
	}

	inline void AppendRuns(std::span<const u8> surface, Vector<u8>& out) {
		for (u32 row = 0; row < PAGE_CELLS; ++row) {
			const u8* cells = surface.data() + static_cast<size_t>(row) * PAGE_CELLS;
			for (u32 at = 0; at < PAGE_CELLS;) {
				u32 run = 1;
				while (at + run < PAGE_CELLS && cells[at + run] == cells[at]) {
					++run;
				}
				out.push_back(static_cast<u8>(run - 1));
				out.push_back(cells[at]);
				at += run;
			}
		}
	}

	inline bool ReadRuns(std::span<const u8> runs, Vector<u8>& surface) {
		surface.resize(static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS);
		size_t cell = 0;
		for (size_t at = 0; at + 1 < runs.size() && cell < surface.size(); at += 2) {
			const size_t count = static_cast<size_t>(runs[at]) + 1;
			if (cell % PAGE_CELLS + count > PAGE_CELLS) {
				return false;
			}
			std::fill_n(surface.begin() + static_cast<std::ptrdiff_t>(cell), count, runs[at + 1]);
			cell += count;
		}
		return cell == surface.size();
	}

	inline u32 PadTo4(size_t size) {
		return static_cast<u32>((size + 3) & ~size_t{3});
	}

	inline u32 CookedHeadBytes(const CookedPageHead& head) {
		return static_cast<u32>(sizeof(CookedPageHead)) + COOKED_NODES_BYTES + COOKED_HEIGHTS_BYTES + PadTo4(head.runsSize);
	}

	struct CookTileFile {
		i32 x = 0;
		i32 z = 0;
		Guid tile;
		Path path;
	};

	struct CookContext {
		Guid terrain;
		TerrainGrid grid;
		Vector<CookTileFile> tiles{GetMemoryResource(MemTag::Editor)};
		Path cacheFolder;
		// unique per cook of terrain, decoded tiles kept per revision
		u64 revision = 0;
	};

	struct CookedTileBytes {
		CookedTileHeader header;
		Vector<CookedPageEntry> entries{GetMemoryResource(MemTag::Asset)};
		Vector<u8> payload{GetMemoryResource(MemTag::Asset)};
	};

	struct CookedFarBytes {
		Vector<CookedFarEntry> entries{GetMemoryResource(MemTag::Asset)};
		Vector<u8> payload{GetMemoryResource(MemTag::Asset)};
	};

	using TileCookHook = bool (*)(const CookContext& context, i32 tileX, i32 tileZ, TextureFamily family, CookedTileBytes& out, str& outError);
	using FarCookHook = bool (*)(const CookContext& context, TextureFamily family, CookedFarBytes& out, str& outError);

	// textures left empty with headOnly
	inline bool ParseCookedPage(std::span<const u8> bytes, PageKey key, const PageFormats& formats, bool headOnly, PageData& out) {
		if (bytes.size() < sizeof(CookedPageHead)) {
			return false;
		}
		CookedPageHead head;
		std::memcpy(&head, bytes.data(), sizeof(head));
		const size_t headBytes = CookedHeadBytes(head);
		if (bytes.size() < headBytes) {
			return false;
		}
		const bool wide = (head.flags & PAGE_FLAG_WIDE_WEIGHTS) != 0;
		if (!headOnly) {
			if (head.normalsSize != PageTextureBytes(formats.normals) || head.weightsSize != PageTextureBytes(formats.weights) ||
				head.wideSize != (wide ? PageTextureBytes(formats.weights) : 0) ||
				bytes.size() < headBytes + static_cast<size_t>(head.normalsSize) + head.weightsSize + head.wideSize) {
				return false;
			}
		}
		out.key = key;
		out.flags = head.flags;
		std::memcpy(out.palette, head.palette, sizeof(out.palette));
		const u8* at = bytes.data() + sizeof(CookedPageHead);
		for (u32 node = 0; node < PAGE_NODE_COUNT; ++node) {
			std::memcpy(&out.nodes[node].lowest, at + node * 6, 2);
			std::memcpy(&out.nodes[node].highest, at + node * 6 + 2, 2);
			std::memcpy(&out.nodes[node].error, at + node * 6 + 4, 2);
		}
		at += COOKED_NODES_BYTES;
		out.heights.resize(PAGE_SAMPLE_COUNT);
		std::memcpy(out.heights.data(), at, static_cast<size_t>(PAGE_SAMPLE_COUNT) * 2);
		at += COOKED_HEIGHTS_BYTES;
		out.surface.clear();
		if (head.runsSize > 0 && !ReadRuns(std::span<const u8>(at, head.runsSize), out.surface)) {
			return false;
		}
		at += PadTo4(head.runsSize);
		const auto take = [&at](Vector<u8>& chain, u32 size) {
			chain.assign(at, at + size);
			at += size;
		};
		out.normals.clear();
		out.weights.clear();
		out.wide.clear();
		if (!headOnly) {
			take(out.normals, head.normalsSize);
			take(out.weights, head.weightsSize);
			if (wide) {
				take(out.wide, head.wideSize);
			}
		}
		return true;
	}

} // namespace Shalltear::TerrainImpl
