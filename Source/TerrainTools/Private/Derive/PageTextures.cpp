#include "Derive/PageTextures.h"

#include "Shalltear/Core/Assert.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		SampleRect TexelRect(u32 level, i32 pageX, i32 pageZ, u32 below) {
			SampleRect rect;
			rect.firstX = pageX * static_cast<i32>(PAGE_CELLS) - static_cast<i32>(PAGE_BORDER);
			rect.firstZ = pageZ * static_cast<i32>(PAGE_CELLS) - static_cast<i32>(PAGE_BORDER);
			rect.lastX = rect.firstX + static_cast<i32>(PAGE_TEXELS) - 1;
			rect.lastZ = rect.firstZ + static_cast<i32>(PAGE_TEXELS) - 1;
			for (u32 at = 0; at < below && at < level; ++at) {
				rect.firstX = rect.firstX * 2 - 1;
				rect.firstZ = rect.firstZ * 2 - 1;
				rect.lastX = rect.lastX * 2 + 1;
				rect.lastZ = rect.lastZ * 2 + 1;
			}
			return rect;
		}

		void ResetOver(const SampleRect& rect, u32 channels, Grid<u8>& out) {
			out.Reset(rect.firstX, rect.firstZ, static_cast<u32>(rect.lastX - rect.firstX + 1), static_cast<u32>(rect.lastZ - rect.firstZ + 1), channels);
		}

		void ExpandToRGBA(std::span<const u8> texels, u32 channels, bool normals, u8* to) {
			const size_t count = texels.size() / channels;
			for (size_t at = 0; at < count; ++at) {
				const u8* from = texels.data() + at * channels;
				u8* rgba = to + at * 4;
				if (normals) {
					rgba[0] = from[0];
					rgba[1] = from[1];
					rgba[2] = 0;
					rgba[3] = 255;
				} else {
					std::memcpy(rgba, from, 4);
				}
			}
		}

		template <typename T>
		void ExtendAny(Grid<T>& grid, Vector<u8>& written) {
			SLT_CORE_ASSERT(written.size() == static_cast<size_t>(grid.width) * grid.height);
			const u32 channels = grid.channels;
			const auto copy = [&](size_t to, size_t from) {
				std::memcpy(grid.values.data() + to * channels, grid.values.data() + from * channels, channels * sizeof(T));
				written[to] = 1;
			};
			for (u32 z = 0; z < grid.height; ++z) {
				const size_t row = static_cast<size_t>(z) * grid.width;
				i32 previous = -1;
				for (u32 x = 0; x < grid.width; ++x) {
					if (!written[row + x]) {
						continue;
					}
					for (u32 fill = static_cast<u32>(previous + 1); fill < x; ++fill) {
						const bool left = previous >= 0 && fill - static_cast<u32>(previous) <= x - fill;
						copy(row + fill, row + (left ? static_cast<u32>(previous) : x));
					}
					previous = static_cast<i32>(x);
				}
				for (u32 fill = static_cast<u32>(previous + 1); previous >= 0 && fill < grid.width; ++fill) {
					copy(row + fill, row + static_cast<u32>(previous));
				}
			}
			i32 previous = -1;
			for (u32 z = 0; z < grid.height; ++z) {
				if (!written[static_cast<size_t>(z) * grid.width]) {
					continue;
				}
				for (u32 fill = static_cast<u32>(previous + 1); fill < z; ++fill) {
					const bool above = previous >= 0 && fill - static_cast<u32>(previous) <= z - fill;
					const u32 from = above ? static_cast<u32>(previous) : z;
					for (u32 x = 0; x < grid.width; ++x) {
						copy(static_cast<size_t>(fill) * grid.width + x, static_cast<size_t>(from) * grid.width + x);
					}
				}
				previous = static_cast<i32>(z);
			}
			for (u32 fill = static_cast<u32>(previous + 1); previous >= 0 && fill < grid.height; ++fill) {
				for (u32 x = 0; x < grid.width; ++x) {
					copy(static_cast<size_t>(fill) * grid.width + x, static_cast<size_t>(previous) * grid.width + x);
				}
			}
		}

	} // anonymous namespace

	SampleRect PageNormalHeights(u32 level, i32 pageX, i32 pageZ) {
		SampleRect rect = TexelRect(level, pageX, pageZ, level);
		rect.firstX -= 1;
		rect.firstZ -= 1;
		rect.lastX += 1;
		rect.lastZ += 1;
		return rect;
	}

	void DerivePageNormals(const Grid<u16>& heights, u32 level, i32 pageX, i32 pageZ, f32 spacing, f32 heightStep, Grid<u8>& out) {
		Grid<u8> finer;
		ResetOver(TexelRect(level, pageX, pageZ, level), 2, finer);
		DeriveNormals(heights, spacing, heightStep, finer);
		for (u32 below = level; below-- > 0;) {
			Grid<u8> coarser;
			ResetOver(TexelRect(level, pageX, pageZ, below), 2, coarser);
			DownsampleNormals(finer, coarser);
			finer = std::move(coarser);
		}
		out = std::move(finer);
	}

	void ResetPageTexels(u32 level, i32 pageX, i32 pageZ, u32 channels, Grid<u8>& out) {
		ResetOver(TexelRect(level, pageX, pageZ, 0), channels, out);
	}

	void ResetParentInput(const Grid<u8>& out, Grid<u8>& fine) {
		fine.Reset(out.x * 2 - 1, out.z * 2 - 1, out.width * 2 + 1, out.height * 2 + 1, out.channels);
	}

	void ExtendWritten(Grid<u8>& grid, Vector<u8>& written) {
		ExtendAny(grid, written);
	}

	void ExtendWritten(Grid<u16>& grid, Vector<u8>& written) {
		ExtendAny(grid, written);
	}

	void BuildTextureChain(std::span<const u8> texels, u32 channels, bool normals, Vector<u8>& out) {
		SLT_CORE_ASSERT(texels.size() == static_cast<size_t>(PAGE_TEXELS) * PAGE_TEXELS * channels && (channels == 2 || channels == 4) &&
						normals == (channels == 2));
		out.resize(PAGE_TEXTURE_BYTES);
		Vector<u8> level{GetMemoryResource(MemTag::Editor)};
		Vector<u8> next{GetMemoryResource(MemTag::Editor)};
		level.assign(texels.begin(), texels.end());
		u32 side = PAGE_TEXELS;
		for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
			ExpandToRGBA(level, channels, normals, out.data() + PageMipOffset(mip));
			if (mip + 1 < PAGE_MIPS) {
				BoxMip(level, side, channels, normals, next);
				std::swap(level, next);
				side = std::max(side / 2, 1u);
			}
		}
	}

} // namespace Shalltear::TerrainTools
