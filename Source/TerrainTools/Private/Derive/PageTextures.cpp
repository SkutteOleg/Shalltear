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

	SampleRect NormalsRectHeights(u32 level, const SampleRect& rect) {
		SampleRect needed = rect;
		for (u32 at = 0; at < level; ++at) {
			needed = SampleRect{needed.firstX * 2 - 1, needed.firstZ * 2 - 1, needed.lastX * 2 + 1, needed.lastZ * 2 + 1};
		}
		return SampleRect{needed.firstX - 1, needed.firstZ - 1, needed.lastX + 1, needed.lastZ + 1};
	}

	void DeriveNormalsRect(const Grid<u16>& heights, u32 level, const SampleRect& rect, f32 spacing, f32 heightStep, Grid<u8>& out) {
		SampleRect rects[MAX_PAGE_LEVELS];
		rects[level] = rect;
		for (u32 below = level; below-- > 0;) {
			const SampleRect& coarse = rects[below + 1];
			rects[below] = SampleRect{coarse.firstX * 2 - 1, coarse.firstZ * 2 - 1, coarse.lastX * 2 + 1, coarse.lastZ * 2 + 1};
		}
		Grid<u8> finer;
		ResetOver(rects[0], 2, finer);
		DeriveNormals(heights, spacing, heightStep, finer);
		for (u32 at = 1; at <= level; ++at) {
			Grid<u8> coarser;
			ResetOver(rects[at], 2, coarser);
			DownsampleNormals(finer, coarser);
			finer = std::move(coarser);
		}
		out = std::move(finer);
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

	SampleRect PageWeightSamples(u32 level, i32 pageX, i32 pageZ) {
		return TexelRect(level, pageX, pageZ, level);
	}

	void LevelPlane(const Grid<u8>& level0, u32 level, i32 pageX, i32 pageZ, Grid<u8>& out) {
		if (level == 0) {
			out = level0;
			return;
		}
		Grid<u8> finer;
		const Grid<u8>* from = &level0;
		for (u32 below = level; below-- > 0;) {
			Grid<u8> coarser;
			ResetOver(TexelRect(level, pageX, pageZ, below), 1, coarser);
			DownsamplePlane(*from, coarser);
			finer = std::move(coarser);
			from = &finer;
		}
		out = std::move(finer);
	}

	void PackPageWeights(std::span<const Grid<u8>* const> planes, std::span<const u16> layers, const Grid<u8>& coverage, PageData& out,
						 Grid<u8>* outTexels, Grid<u8>* outWide) {
		SLT_CORE_ASSERT(planes.size() == layers.size() && !planes.empty());
		const Grid<u8>& shape = *planes[0];
		Vector<u64> sums(NO_LAYER, u64{0}, GetMemoryResource(MemTag::Editor));
		for (size_t at = 0; at < planes.size(); ++at) {
			if (layers[at] >= NO_LAYER) {
				continue;
			}
			u64 sum = 0;
			for (const u8 value : planes[at]->values) {
				sum += value;
			}
			sums[layers[at]] += sum;
		}
		u8 palette[PALETTE_SIZE];
		const u32 count = PickPalette(sums, palette);
		const Grid<u8>* kept[PALETTE_SIZE] = {};
		for (u32 entry = 0; entry < count; ++entry) {
			for (size_t at = 0; at < planes.size(); ++at) {
				kept[entry] = layers[at] == palette[entry] ? planes[at] : kept[entry];
			}
		}
		std::copy(std::begin(palette), std::end(palette), std::begin(out.palette));
		if (count == 0) {
			out.palette[0] = 0;
		}
		out.flags &= ~(PAGE_FLAG_HOLES | PAGE_FLAG_WIDE_WEIGHTS);
		for (const u8 value : coverage.values) {
			if (value < 255) {
				out.flags |= PAGE_FLAG_HOLES;
				break;
			}
		}
		Grid<u8> texels;
		texels.Reset(shape.x, shape.z, shape.width, shape.height, 4);
		PackWeights(kept, coverage, 0, texels);
		BuildTextureChain(texels.values, 4, false, out.weights);
		out.wide.clear();
		Grid<u8> wide;
		if (count > 4) {
			wide.Reset(shape.x, shape.z, shape.width, shape.height, 4);
			PackWeights(kept, coverage, 4, wide);
			BuildTextureChain(wide.values, 4, false, out.wide);
			out.flags |= PAGE_FLAG_WIDE_WEIGHTS;
		}
		if (outTexels) {
			*outTexels = std::move(texels);
		}
		if (outWide) {
			*outWide = std::move(wide);
		}
	}

	void DerivePageWeights(std::span<const Grid<u8>* const> planes, std::span<const u16> layers, const Grid<u8>& holes, u32 level, i32 pageX, i32 pageZ,
						   PageData& out, Grid<u8>* outTexels, Grid<u8>* outWide) {
		SLT_CORE_ASSERT(planes.size() == layers.size());
		Vector<Grid<u8>> leveled(planes.size(), Grid<u8>{}, GetMemoryResource(MemTag::Editor));
		Vector<const Grid<u8>*> pointers{GetMemoryResource(MemTag::Editor)};
		for (size_t at = 0; at < planes.size(); ++at) {
			LevelPlane(*planes[at], level, pageX, pageZ, leveled[at]);
			pointers.push_back(&leveled[at]);
		}
		Grid<u8> coverage;
		if (!holes.values.empty()) {
			LevelPlane(holes, level, pageX, pageZ, coverage);
			for (u8& value : coverage.values) {
				value = static_cast<u8>(255 - value);
			}
		}
		if (pointers.empty()) {
			Grid<u8> full;
			ResetOver(TexelRect(level, pageX, pageZ, 0), 1, full);
			std::fill(full.values.begin(), full.values.end(), u8{255});
			const Grid<u8>* only[1] = {&full};
			const u16 first[1] = {0};
			PackPageWeights(only, first, coverage, out, outTexels, outWide);
		} else {
			PackPageWeights(pointers, layers, coverage, out, outTexels, outWide);
		}
		out.surface.clear();
		if (level != 0) {
			return;
		}
		Vector<u8> surfaceLayers{GetMemoryResource(MemTag::Editor)};
		Vector<const Grid<u8>*> surfacePlanes{GetMemoryResource(MemTag::Editor)};
		for (size_t at = 0; at < planes.size(); ++at) {
			if (layers[at] < NO_LAYER) {
				surfaceLayers.push_back(static_cast<u8>(layers[at]));
				surfacePlanes.push_back(planes[at]);
			}
		}
		Grid<u8> surface;
		surface.Reset(pageX * static_cast<i32>(PAGE_CELLS), pageZ * static_cast<i32>(PAGE_CELLS), PAGE_CELLS, PAGE_CELLS, 1);
		if (surfacePlanes.empty()) {
			std::fill(surface.values.begin(), surface.values.end(), u8{0});
		} else {
			DeriveSurfaceMap(surfacePlanes, surfaceLayers, holes, surface);
		}
		out.surface = std::move(surface.values);
	}

	void UnpackWeights(const u8 palette[PALETTE_SIZE], const Grid<u8>& texels, const Grid<u8>& wide, Vector<u16>& outLayers, Vector<Grid<u8>>& outPlanes) {
		outLayers.clear();
		outPlanes.clear();
		for (u32 entry = 0; entry < PALETTE_SIZE; ++entry) {
			if (palette[entry] == NO_LAYER) {
				continue;
			}
			const Grid<u8>& source = entry < 4 ? texels : wide;
			if (source.values.empty()) {
				continue;
			}
			Grid<u8> plane;
			plane.Reset(source.x, source.z, source.width, source.height, 1);
			const u32 channel = entry & 3u;
			for (size_t at = 0; at < plane.values.size(); ++at) {
				plane.values[at] = source.values[at * 4 + channel];
			}
			outLayers.push_back(palette[entry]);
			outPlanes.push_back(std::move(plane));
		}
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

	void UpdateTextureChain(Vector<u8>& chain, std::span<const u8> texels, u32 channels, bool normals, const PageRect& rect) {
		const u32 width = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 height = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		SLT_CORE_ASSERT(chain.size() == PAGE_TEXTURE_BYTES && !rect.IsEmpty() && rect.firstX >= 0 && rect.firstZ >= 0 &&
						rect.lastX < static_cast<i32>(PAGE_TEXELS) && rect.lastZ < static_cast<i32>(PAGE_TEXELS) &&
						texels.size() == static_cast<size_t>(width) * height * channels);
		for (u32 z = 0; z < height; ++z) {
			const size_t to = (static_cast<size_t>(rect.firstZ + static_cast<i32>(z)) * PAGE_TEXELS + static_cast<size_t>(rect.firstX)) * 4;
			ExpandToRGBA(texels.subspan(static_cast<size_t>(z) * width * channels, static_cast<size_t>(width) * channels), channels, normals, chain.data() + to);
		}
		i32 firstX = rect.firstX;
		i32 firstZ = rect.firstZ;
		i32 lastX = rect.lastX;
		i32 lastZ = rect.lastZ;
		for (u32 mip = 1; mip < PAGE_MIPS; ++mip) {
			const i32 side = static_cast<i32>(PageMipSide(mip));
			firstX = std::min(firstX >> 1, side - 1);
			firstZ = std::min(firstZ >> 1, side - 1);
			lastX = std::min(lastX >> 1, side - 1);
			lastZ = std::min(lastZ >> 1, side - 1);
			BoxMipRect(chain.data() + PageMipOffset(mip - 1), PageMipSide(mip - 1), chain.data() + PageMipOffset(mip), static_cast<u32>(side), firstX, firstZ,
					   lastX, lastZ, normals);
		}
	}

} // namespace Shalltear::TerrainTools
