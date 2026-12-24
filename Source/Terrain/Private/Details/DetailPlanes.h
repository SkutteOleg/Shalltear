#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"

#include <algorithm>
#include <cstring>
#include <span>

// inline only (TerrainTools includes it, doesn't link Terrain)
namespace Shalltear::TerrainImpl {

	inline constexpr u32 DETAIL_PLANE_BLOCK = 32;
	inline constexpr u32 DETAIL_PLANE_BLOCKS = (PAGE_SAMPLES + DETAIL_PLANE_BLOCK - 1) / DETAIL_PLANE_BLOCK;

	// u16 kind, u16 0, then blocks: 0 absent, 1 constant, 2 raw
	inline void EncodeDetailPlanes(std::span<const PageDetailPlane> planes, Vector<u8>& out) {
		const auto put16 = [&out](u16 value) {
			out.push_back(static_cast<u8>(value));
			out.push_back(static_cast<u8>(value >> 8));
		};
		put16(static_cast<u16>(planes.size()));
		put16(0);
		for (const PageDetailPlane& plane : planes) {
			put16(plane.kind);
			put16(0);
			for (u32 blockZ = 0; blockZ < DETAIL_PLANE_BLOCKS; ++blockZ) {
				for (u32 blockX = 0; blockX < DETAIL_PLANE_BLOCKS; ++blockX) {
					const u32 firstX = blockX * DETAIL_PLANE_BLOCK;
					const u32 firstZ = blockZ * DETAIL_PLANE_BLOCK;
					const u32 width = std::min(DETAIL_PLANE_BLOCK, PAGE_SAMPLES - firstX);
					const u32 height = std::min(DETAIL_PLANE_BLOCK, PAGE_SAMPLES - firstZ);
					const u8 first = plane.density[static_cast<size_t>(firstZ) * PAGE_SAMPLES + firstX];
					bool constant = true;
					for (u32 z = 0; z < height && constant; ++z) {
						const u8* row = plane.density.data() + static_cast<size_t>(firstZ + z) * PAGE_SAMPLES + firstX;
						constant = std::all_of(row, row + width, [first](u8 value) { return value == first; });
					}
					if (constant && first == 0) {
						out.push_back(0);
					} else if (constant) {
						out.push_back(1);
						out.push_back(first);
					} else {
						out.push_back(2);
						for (u32 z = 0; z < height; ++z) {
							const u8* row = plane.density.data() + static_cast<size_t>(firstZ + z) * PAGE_SAMPLES + firstX;
							out.insert(out.end(), row, row + width);
						}
					}
				}
			}
		}
	}

	inline bool DecodeDetailPlanes(std::span<const u8> bytes, Vector<PageDetailPlane>& out) {
		out.clear();
		size_t at = 0;
		const auto take16 = [&bytes, &at](u16& value) {
			if (bytes.size() - at < 2) {
				return false;
			}
			value = static_cast<u16>(bytes[at] | (bytes[at + 1] << 8));
			at += 2;
			return true;
		};
		u16 count = 0;
		u16 zero = 0;
		if (!take16(count) || !take16(zero)) {
			return false;
		}
		for (u16 index = 0; index < count; ++index) {
			PageDetailPlane& plane = out.emplace_back();
			if (!take16(plane.kind) || !take16(zero)) {
				return false;
			}
			plane.density.assign(PAGE_SAMPLE_COUNT, u8{0});
			for (u32 blockZ = 0; blockZ < DETAIL_PLANE_BLOCKS; ++blockZ) {
				for (u32 blockX = 0; blockX < DETAIL_PLANE_BLOCKS; ++blockX) {
					const u32 firstX = blockX * DETAIL_PLANE_BLOCK;
					const u32 firstZ = blockZ * DETAIL_PLANE_BLOCK;
					const u32 width = std::min(DETAIL_PLANE_BLOCK, PAGE_SAMPLES - firstX);
					const u32 height = std::min(DETAIL_PLANE_BLOCK, PAGE_SAMPLES - firstZ);
					if (at >= bytes.size()) {
						return false;
					}
					const u8 form = bytes[at++];
					if (form == 0) {
						continue;
					}
					if (form == 1) {
						if (at >= bytes.size()) {
							return false;
						}
						const u8 value = bytes[at++];
						for (u32 z = 0; z < height; ++z) {
							std::memset(plane.density.data() + static_cast<size_t>(firstZ + z) * PAGE_SAMPLES + firstX, value, width);
						}
						continue;
					}
					if (form != 2 || bytes.size() - at < static_cast<size_t>(width) * height) {
						return false;
					}
					for (u32 z = 0; z < height; ++z) {
						std::memcpy(plane.density.data() + static_cast<size_t>(firstZ + z) * PAGE_SAMPLES + firstX, bytes.data() + at, width);
						at += width;
					}
				}
			}
		}
		return at == bytes.size();
	}

} // namespace Shalltear::TerrainImpl
