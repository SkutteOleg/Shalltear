#include "Derive/Derive.h"

#include "Shalltear/Core/Assert.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr u32 PATCH_SAMPLES = PATCH_CELLS + 1;

		u32 ScaledCellError(const u16* corner, size_t stride, u32 step) {
			const i32 scale = static_cast<i32>(step);
			const i32 h00 = corner[0];
			const i32 h10 = corner[step];
			const i32 h01 = corner[stride * step];
			const i32 h11 = corner[stride * step + step];
			i32 worst = 0;
			for (i32 z = 0; z <= scale; ++z) {
				const u16* row = corner + stride * static_cast<size_t>(z);
				const i32 lowerBase = h00 * scale + (h01 - h00) * z;
				const i32 upperBase = h11 * scale + (h10 - h11) * (scale - z);
				const i32 split = scale - z;
				for (i32 x = 0; x <= split; ++x) {
					const i32 surface = lowerBase + (h10 - h00) * x;
					worst = std::max(worst, std::abs(surface - row[x] * scale));
				}
				for (i32 x = split + 1; x <= scale; ++x) {
					const i32 surface = upperBase + (h01 - h11) * (scale - x);
					worst = std::max(worst, std::abs(surface - row[x] * scale));
				}
			}
			return static_cast<u32>(worst);
		}

		u16 StepsRoundedUp(u32 scaledError, u32 scale) {
			return static_cast<u16>(std::min<u32>((scaledError + scale - 1) / scale, 0xFFFF));
		}

		void Merge(PageNode& into, const PageNode& from) {
			if (from.IsEmpty()) {
				return;
			}
			into.lowest = std::min(into.lowest, from.lowest);
			into.highest = std::max(into.highest, from.highest);
			into.error = std::max(into.error, from.error);
		}

		struct NormalTable {
			f32 values[256];

			NormalTable() {
				for (u32 i = 0; i < 256; ++i) {
					values[i] = static_cast<f32>(i) / 255.0f * 2.0f - 1.0f;
				}
			}
		};

		const NormalTable& GetNormalTable() {
			static const NormalTable table;
			return table;
		}

		u8 EncodeNormal(f32 value) {
			return static_cast<u8>(std::clamp(value * 127.5f + 127.5f, 0.0f, 255.0f) + 0.5f);
		}

		struct Normal {
			f32 x = 0.0f;
			f32 y = 0.0f;
			f32 z = 0.0f;

			void Add(const u8* texel, f32 weight) {
				const f32* table = GetNormalTable().values;
				const f32 nx = table[texel[0]];
				const f32 nz = table[texel[1]];
				x += nx * weight;
				z += nz * weight;
				y += std::sqrt(std::max(0.0f, 1.0f - nx * nx - nz * nz)) * weight;
			}

			void Write(u8* texel) const {
				const f32 length = std::sqrt(x * x + y * y + z * z);
				const f32 scale = length > 1e-6f ? 1.0f / length : 0.0f;
				texel[0] = EncodeNormal(x * scale);
				texel[1] = EncodeNormal(z * scale);
			}
		};

	} // anonymous namespace

	void DecimateHeights(const Grid<u16>& fine, Grid<u16>& out) {
		SLT_CORE_ASSERT(out.width > 0 && out.height > 0 &&
						fine.Covers(out.x * 2, out.z * 2, (out.x + static_cast<i32>(out.width) - 1) * 2, (out.z + static_cast<i32>(out.height) - 1) * 2));
		for (u32 z = 0; z < out.height; ++z) {
			const u16* from = fine.At(out.x * 2, (out.z + static_cast<i32>(z)) * 2);
			u16* to = out.At(out.x, out.z + static_cast<i32>(z));
			for (u32 x = 0; x < out.width; ++x) {
				to[x] = from[static_cast<size_t>(x) * 2];
			}
		}
	}

	void ExtractPageHeights(const Grid<u16>& level0, u32 level, i32 pageX, i32 pageZ, std::span<u16> out) {
		const i32 step = 1 << level;
		const i32 firstX = pageX * static_cast<i32>(PAGE_CELLS) * step;
		const i32 firstZ = pageZ * static_cast<i32>(PAGE_CELLS) * step;
		SLT_CORE_ASSERT(out.size() == PAGE_SAMPLE_COUNT && level0.channels == 1 &&
						level0.Covers(firstX, firstZ, firstX + static_cast<i32>(PAGE_CELLS) * step, firstZ + static_cast<i32>(PAGE_CELLS) * step));
		for (u32 z = 0; z < PAGE_SAMPLES; ++z) {
			const u16* from = level0.At(firstX, firstZ + static_cast<i32>(z) * step);
			u16* to = out.data() + static_cast<size_t>(z) * PAGE_SAMPLES;
			for (u32 x = 0; x < PAGE_SAMPLES; ++x) {
				to[x] = from[static_cast<size_t>(x) * static_cast<size_t>(step)];
			}
		}
	}

	namespace {

		PageNode LeafNode(std::span<const u16> heights, u32 side, u32 px, u32 pz) {
			u16 lowest = 0xFFFF;
			u16 highest = 0;
			for (u32 z = 0; z < PATCH_SAMPLES; ++z) {
				const u16* row = heights.data() + static_cast<size_t>(pz * PATCH_CELLS + z) * side + px * PATCH_CELLS;
				for (u32 x = 0; x < PATCH_SAMPLES; ++x) {
					lowest = std::min(lowest, row[x]);
					highest = std::max(highest, row[x]);
				}
			}
			return PageNode{lowest, highest, 0};
		}

		PageNode LevelNode(std::span<const u16> heights, u32 side, const Vector<PageNode>& finer, u32 count, u32 level, u32 px, u32 pz) {
			const u32 step = 1u << level;
			PageNode node;
			u16 under = 0;
			for (u32 child = 0; child < 4; ++child) {
				const PageNode& from = finer[static_cast<size_t>(pz * 2 + (child >> 1)) * (count * 2) + px * 2 + (child & 1)];
				node.lowest = std::min(node.lowest, from.lowest);
				node.highest = std::max(node.highest, from.highest);
				under = std::max(under, from.error);
			}
			u32 worst = 0;
			for (u32 cz = 0; cz < PATCH_CELLS; ++cz) {
				const u16* row = heights.data() + static_cast<size_t>((pz * PATCH_CELLS + cz) * step) * side + px * PATCH_CELLS * step;
				for (u32 cx = 0; cx < PATCH_CELLS; ++cx) {
					worst = std::max(worst, ScaledCellError(row + static_cast<size_t>(cx) * step, side, step));
				}
			}
			node.error = std::max(StepsRoundedUp(worst, step), under);
			return node;
		}

		PageNode RoughLevelNode(std::span<const u16> heights, u32 side, const Vector<PageNode>& finer, u32 count, u32 level, u32 px, u32 pz, u16 previous,
								i32 lowX, i32 lowZ, i32 highX, i32 highZ) {
			const u32 step = 1u << level;
			const i32 size = static_cast<i32>(step);
			PageNode node;
			u16 under = previous;
			for (u32 child = 0; child < 4; ++child) {
				const PageNode& from = finer[static_cast<size_t>(pz * 2 + (child >> 1)) * (count * 2) + px * 2 + (child & 1)];
				node.lowest = std::min(node.lowest, from.lowest);
				node.highest = std::max(node.highest, from.highest);
				under = std::max(under, from.error);
			}
			const u32 fromX = std::max(px * PATCH_CELLS, static_cast<u32>(std::max((lowX - 1) / size, 0)));
			const u32 fromZ = std::max(pz * PATCH_CELLS, static_cast<u32>(std::max((lowZ - 1) / size, 0)));
			const u32 toX = std::min(px * PATCH_CELLS + PATCH_CELLS - 1, static_cast<u32>(highX / size));
			const u32 toZ = std::min(pz * PATCH_CELLS + PATCH_CELLS - 1, static_cast<u32>(highZ / size));
			u32 worst = 0;
			for (u32 cellZ = fromZ; cellZ <= toZ; ++cellZ) {
				const u16* row = heights.data() + static_cast<size_t>(cellZ * step) * side;
				for (u32 cellX = fromX; cellX <= toX; ++cellX) {
					worst = std::max(worst, ScaledCellError(row + static_cast<size_t>(cellX) * step, side, step));
				}
			}
			node.error = std::max(StepsRoundedUp(worst, step), under);
			return node;
		}

	} // anonymous namespace

	void DeriveTilePatches(std::span<const u16> heights, u32 tilePages, TilePatches& out) {
		const u32 cells = PAGE_CELLS * tilePages;
		const u32 side = cells + 1;
		SLT_CORE_ASSERT(heights.size() == static_cast<size_t>(side) * side);
		out.tilePages = tilePages;
		out.levelCount = TileLevelCount(tilePages) + NODE_DEPTHS - 1;

		const u32 finest = cells / PATCH_CELLS;
		Vector<PageNode>& leaves = out.levels[0];
		leaves.assign(static_cast<size_t>(finest) * finest, PageNode{});
		for (u32 pz = 0; pz < finest; ++pz) {
			for (u32 px = 0; px < finest; ++px) {
				leaves[static_cast<size_t>(pz) * finest + px] = LeafNode(heights, side, px, pz);
			}
		}

		for (u32 level = 1; level < out.levelCount; ++level) {
			const u32 count = finest >> level;
			Vector<PageNode>& nodes = out.levels[level];
			nodes.assign(static_cast<size_t>(count) * count, PageNode{});
			for (u32 pz = 0; pz < count; ++pz) {
				for (u32 px = 0; px < count; ++px) {
					nodes[static_cast<size_t>(pz) * count + px] = LevelNode(heights, side, out.levels[level - 1], count, level, px, pz);
				}
			}
		}
		for (u32 level = out.levelCount; level < MAX_TILE_PATCH_LEVELS; ++level) {
			out.levels[level].clear();
		}
	}

	void UpdateTilePatches(std::span<const u16> heights, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ, TilePatches& patches, bool rough) {
		const u32 cells = PAGE_CELLS * patches.tilePages;
		const u32 side = cells + 1;
		SLT_CORE_ASSERT(heights.size() == static_cast<size_t>(side) * side && patches.levelCount > 0);
		const u32 finest = cells / PATCH_CELLS;
		const i32 lowX = std::max(firstX, 0);
		const i32 lowZ = std::max(firstZ, 0);
		const i32 highX = std::min(lastX, static_cast<i32>(cells));
		const i32 highZ = std::min(lastZ, static_cast<i32>(cells));
		if (lowX > highX || lowZ > highZ) {
			return;
		}
		for (u32 level = 0; level < patches.levelCount; ++level) {
			const u32 count = finest >> level;
			const i32 size = static_cast<i32>(PATCH_CELLS << level);
			const u32 fromX = static_cast<u32>(std::max((lowX - 1) / size, 0));
			const u32 fromZ = static_cast<u32>(std::max((lowZ - 1) / size, 0));
			const u32 toX = std::min(static_cast<u32>(highX / size), count - 1);
			const u32 toZ = std::min(static_cast<u32>(highZ / size), count - 1);
			Vector<PageNode>& nodes = patches.levels[level];
			for (u32 pz = fromZ; pz <= toZ; ++pz) {
				for (u32 px = fromX; px <= toX; ++px) {
					PageNode& node = nodes[static_cast<size_t>(pz) * count + px];
					if (level == 0) {
						node = LeafNode(heights, side, px, pz);
					} else if (rough) {
						node = RoughLevelNode(heights, side, patches.levels[level - 1], count, level, px, pz, node.error, lowX, lowZ, highX, highZ);
					} else {
						node = LevelNode(heights, side, patches.levels[level - 1], count, level, px, pz);
					}
				}
			}
		}
	}

	void GetPageNodes(const TilePatches& patches, u32 level, u32 pageX, u32 pageZ, std::span<PageNode> out) {
		SLT_CORE_ASSERT(out.size() == PAGE_NODE_COUNT && level + NODE_DEPTHS <= patches.levelCount);
		const u32 finest = PAGE_CELLS * patches.tilePages / PATCH_CELLS;
		for (u32 depth = 0; depth < NODE_DEPTHS; ++depth) {
			const u32 patchLevel = level + NODE_DEPTHS - 1 - depth;
			const u32 perTile = finest >> patchLevel;
			const u32 perPage = 1u << depth;
			const Vector<PageNode>& nodes = patches.levels[patchLevel];
			for (u32 z = 0; z < perPage; ++z) {
				for (u32 x = 0; x < perPage; ++x) {
					out[NodeIndex(depth, x, z)] = nodes[static_cast<size_t>(pageZ * perPage + z) * perTile + pageX * perPage + x];
				}
			}
		}
	}

	void ComposeParentHeights(const u16* const childHeights[4], std::span<u16> out) {
		SLT_CORE_ASSERT(out.size() == PAGE_SAMPLE_COUNT);
		constexpr u32 HALF = PAGE_CELLS / 2;
		Vector<u8> filled(PAGE_SAMPLE_COUNT, u8{0}, GetMemoryResource(MemTag::Editor));
		std::fill(out.begin(), out.end(), u16{0});
		for (u32 child = 0; child < 4; ++child) {
			const u16* from = childHeights[child];
			if (!from) {
				continue;
			}
			const u32 originX = (child & 1) * HALF;
			const u32 originZ = (child >> 1) * HALF;
			for (u32 z = 0; z <= HALF; ++z) {
				const size_t row = static_cast<size_t>(originZ + z) * PAGE_SAMPLES + originX;
				for (u32 x = 0; x <= HALF; ++x) {
					out[row + x] = from[static_cast<size_t>(z) * 2 * PAGE_SAMPLES + static_cast<size_t>(x) * 2];
					filled[row + x] = 1;
				}
			}
		}
		for (u32 pass = 0; pass < 2; ++pass) {
			for (u32 line = 0; line < PAGE_SAMPLES; ++line) {
				const size_t first = pass == 0 ? static_cast<size_t>(line) * PAGE_SAMPLES : line;
				const size_t stride = pass == 0 ? 1 : PAGE_SAMPLES;
				i32 firstFilled = -1;
				i32 lastFilled = -1;
				for (u32 at = 0; at < PAGE_SAMPLES; ++at) {
					if (filled[first + at * stride]) {
						firstFilled = firstFilled < 0 ? static_cast<i32>(at) : firstFilled;
						lastFilled = static_cast<i32>(at);
					}
				}
				if (firstFilled < 0) {
					continue;
				}
				for (u32 at = 0; at < PAGE_SAMPLES; ++at) {
					const size_t index = first + at * stride;
					if (!filled[index]) {
						const i32 from = static_cast<i32>(at) < firstFilled ? firstFilled : lastFilled;
						out[index] = out[first + static_cast<size_t>(from) * stride];
						filled[index] = 1;
					}
				}
			}
		}
	}

	void DeriveParentNodes(std::span<const u16> heights, const u16* const childHeights[4], const PageNode* const childNodes[4],
						   std::span<PageNode> out) {
		SLT_CORE_ASSERT(heights.size() == PAGE_SAMPLE_COUNT && out.size() == PAGE_NODE_COUNT);
		constexpr u32 LEAVES = 1u << (NODE_DEPTHS - 1);
		for (u32 nz = 0; nz < LEAVES; ++nz) {
			for (u32 nx = 0; nx < LEAVES; ++nx) {
				PageNode node;
				const u32 child = (nz / (LEAVES / 2)) * 2 + nx / (LEAVES / 2);
				if (childNodes[child] && childHeights[child]) {
					const u32 cx = (nx % (LEAVES / 2)) * 2;
					const u32 cz = (nz % (LEAVES / 2)) * 2;
					for (u32 sub = 0; sub < 4; ++sub) {
						Merge(node, childNodes[child][NodeIndex(NODE_DEPTHS - 1, cx + (sub & 1), cz + (sub >> 1))]);
					}
					if (!node.IsEmpty()) {
						u32 worst = 0;
						for (u32 z = 0; z < PATCH_CELLS; ++z) {
							const u16* row = childHeights[child] + static_cast<size_t>(cz * PATCH_CELLS + z * 2) * PAGE_SAMPLES + cx * PATCH_CELLS;
							for (u32 x = 0; x < PATCH_CELLS; ++x) {
								worst = std::max(worst, ScaledCellError(row + static_cast<size_t>(x) * 2, PAGE_SAMPLES, 2));
							}
						}
						node.error = static_cast<u16>(std::min<u32>(node.error + StepsRoundedUp(worst, 2), 0xFFFF));
					}
				}
				out[NodeIndex(NODE_DEPTHS - 1, nx, nz)] = node;
			}
		}
		for (i32 depth = static_cast<i32>(NODE_DEPTHS) - 2; depth >= 0; --depth) {
			const u32 count = 1u << depth;
			const u32 step = 1u << (NODE_DEPTHS - 1 - static_cast<u32>(depth));
			for (u32 nz = 0; nz < count; ++nz) {
				for (u32 nx = 0; nx < count; ++nx) {
					PageNode node;
					for (u32 sub = 0; sub < 4; ++sub) {
						Merge(node, out[NodeIndex(static_cast<u32>(depth) + 1, nx * 2 + (sub & 1), nz * 2 + (sub >> 1))]);
					}
					if (!node.IsEmpty()) {
						u32 worst = 0;
						const u32 half = step / 2;
						for (u32 z = 0; z < PATCH_CELLS; ++z) {
							for (u32 x = 0; x < PATCH_CELLS; ++x) {
								const u16* corner = heights.data() + static_cast<size_t>((nz * PATCH_CELLS + z) * step) * PAGE_SAMPLES + (nx * PATCH_CELLS + x) * step;
								const i32 h00 = corner[0];
								const i32 h10 = corner[step];
								const i32 h01 = corner[static_cast<size_t>(step) * PAGE_SAMPLES];
								const i32 h11 = corner[static_cast<size_t>(step) * PAGE_SAMPLES + step];
								const i32 top = corner[half];
								const i32 left = corner[static_cast<size_t>(half) * PAGE_SAMPLES];
								const i32 middle = corner[static_cast<size_t>(half) * PAGE_SAMPLES + half];
								const i32 right = corner[static_cast<size_t>(half) * PAGE_SAMPLES + step];
								const i32 bottom = corner[static_cast<size_t>(step) * PAGE_SAMPLES + half];
								worst = std::max<u32>(worst, static_cast<u32>(std::abs(h00 + h10 - top * 2)));
								worst = std::max<u32>(worst, static_cast<u32>(std::abs(h00 + h01 - left * 2)));
								worst = std::max<u32>(worst, static_cast<u32>(std::abs(h10 + h01 - middle * 2)));
								worst = std::max<u32>(worst, static_cast<u32>(std::abs(h10 + h11 - right * 2)));
								worst = std::max<u32>(worst, static_cast<u32>(std::abs(h01 + h11 - bottom * 2)));
							}
						}
						node.error = static_cast<u16>(std::min<u32>(node.error + StepsRoundedUp(worst, 2), 0xFFFF));
					}
					out[NodeIndex(static_cast<u32>(depth), nx, nz)] = node;
				}
			}
		}
	}

	void DeriveNormals(const Grid<u16>& heights, f32 cell, f32 heightStep, Grid<u8>& out) {
		SLT_CORE_ASSERT(out.channels == 2 && heights.channels == 1 &&
						heights.Covers(out.x - 1, out.z - 1, out.x + static_cast<i32>(out.width), out.z + static_cast<i32>(out.height)));
		const f32 slope = heightStep / (2.0f * cell);
		for (u32 z = 0; z < out.height; ++z) {
			const i32 sampleZ = out.z + static_cast<i32>(z);
			const u16* row = heights.At(out.x, sampleZ);
			const u16* above = heights.At(out.x, sampleZ - 1);
			const u16* below = heights.At(out.x, sampleZ + 1);
			u8* to = out.At(out.x, sampleZ);
			for (u32 x = 0; x < out.width; ++x) {
				const f32 dx = static_cast<f32>(static_cast<i32>(row[static_cast<size_t>(x) + 1]) - static_cast<i32>(row[static_cast<i32>(x) - 1])) * slope;
				const f32 dz = static_cast<f32>(static_cast<i32>(below[x]) - static_cast<i32>(above[x])) * slope;
				const f32 scale = 1.0f / std::sqrt(dx * dx + dz * dz + 1.0f);
				to[static_cast<size_t>(x) * 2] = EncodeNormal(-dx * scale);
				to[static_cast<size_t>(x) * 2 + 1] = EncodeNormal(-dz * scale);
			}
		}
	}

	void DownsampleNormals(const Grid<u8>& fine, Grid<u8>& out) {
		SLT_CORE_ASSERT(out.channels == 2 && fine.channels == 2 &&
						fine.Covers(out.x * 2 - 1, out.z * 2 - 1, (out.x + static_cast<i32>(out.width) - 1) * 2 + 1,
									(out.z + static_cast<i32>(out.height) - 1) * 2 + 1));
		const f32* table = GetNormalTable().values;
		const u32 width = out.width;
		const u32 span = width * 2 + 1;
		Vector<f32> decoded(static_cast<size_t>(span) * 3, 0.0f, GetMemoryResource(MemTag::Editor));
		Vector<f32> sums(static_cast<size_t>(width) * 9, 0.0f, GetMemoryResource(MemTag::Editor));
		f32* top = sums.data();
		f32* middle = top + static_cast<size_t>(width) * 3;
		f32* bottom = middle + static_cast<size_t>(width) * 3;
		const auto across = [&](i32 fineZ, f32* to) {
			const u8* row = fine.At(out.x * 2 - 1, fineZ);
			for (u32 at = 0; at < span; ++at) {
				const f32 nx = table[row[static_cast<size_t>(at) * 2]];
				const f32 nz = table[row[static_cast<size_t>(at) * 2 + 1]];
				decoded[static_cast<size_t>(at) * 3] = nx;
				decoded[static_cast<size_t>(at) * 3 + 1] = std::sqrt(std::max(0.0f, 1.0f - nx * nx - nz * nz));
				decoded[static_cast<size_t>(at) * 3 + 2] = nz;
			}
			for (u32 x = 0; x < width; ++x) {
				const f32* left = decoded.data() + static_cast<size_t>(x) * 6;
				for (u32 axis = 0; axis < 3; ++axis) {
					to[static_cast<size_t>(x) * 3 + axis] = left[axis] + left[3 + axis] * 2.0f + left[6 + axis];
				}
			}
		};
		across(out.z * 2 - 1, top);
		for (u32 z = 0; z < out.height; ++z) {
			const i32 centerZ = (out.z + static_cast<i32>(z)) * 2;
			across(centerZ, middle);
			across(centerZ + 1, bottom);
			u8* to = out.At(out.x, out.z + static_cast<i32>(z));
			for (u32 x = 0; x < width; ++x) {
				const size_t at = static_cast<size_t>(x) * 3;
				Normal sum;
				sum.x = top[at] + middle[at] * 2.0f + bottom[at];
				sum.y = top[at + 1] + middle[at + 1] * 2.0f + bottom[at + 1];
				sum.z = top[at + 2] + middle[at + 2] * 2.0f + bottom[at + 2];
				sum.Write(to + static_cast<size_t>(x) * 2);
			}
			std::swap(top, bottom);
		}
	}

	void DownsamplePlane(const Grid<u8>& fine, Grid<u8>& out) {
		SLT_CORE_ASSERT(out.channels == 1 && fine.channels == 1 &&
						fine.Covers(out.x * 2 - 1, out.z * 2 - 1, (out.x + static_cast<i32>(out.width) - 1) * 2 + 1,
									(out.z + static_cast<i32>(out.height) - 1) * 2 + 1));
		for (u32 z = 0; z < out.height; ++z) {
			const i32 centerZ = (out.z + static_cast<i32>(z)) * 2;
			const u8* above = fine.At(out.x * 2 - 1, centerZ - 1);
			const u8* row = fine.At(out.x * 2 - 1, centerZ);
			const u8* below = fine.At(out.x * 2 - 1, centerZ + 1);
			u8* to = out.At(out.x, out.z + static_cast<i32>(z));
			for (u32 x = 0; x < out.width; ++x) {
				const size_t at = static_cast<size_t>(x) * 2;
				const u32 sum = above[at] + above[at + 1] * 2u + above[at + 2] + (row[at] + row[at + 1] * 2u + row[at + 2]) * 2u + below[at] +
								below[at + 1] * 2u + below[at + 2];
				to[x] = static_cast<u8>((sum + 8) / 16);
			}
		}
	}

	u32 PickPalette(std::span<const u64> layerSums, std::span<u8> outPalette) {
		Vector<u8> used{GetMemoryResource(MemTag::Editor)};
		for (size_t layer = 0; layer < layerSums.size() && layer < NO_LAYER; ++layer) {
			if (layerSums[layer] > 0) {
				used.push_back(static_cast<u8>(layer));
			}
		}
		std::sort(used.begin(), used.end(), [&](u8 a, u8 b) { return layerSums[a] != layerSums[b] ? layerSums[a] > layerSums[b] : a < b; });
		const u32 count = static_cast<u32>(std::min(used.size(), outPalette.size()));
		for (size_t entry = 0; entry < outPalette.size(); ++entry) {
			outPalette[entry] = entry < count ? used[entry] : NO_LAYER;
		}
		return count;
	}

	void PackWeights(std::span<const Grid<u8>* const> kept, const Grid<u8>& coverage, u32 first, Grid<u8>& out) {
		SLT_CORE_ASSERT(out.channels == 4 && kept.size() <= PALETTE_SIZE);
		for (u32 z = 0; z < out.height; ++z) {
			const i32 sampleZ = out.z + static_cast<i32>(z);
			u8* to = out.At(out.x, sampleZ);
			for (u32 x = 0; x < out.width; ++x) {
				const i32 sampleX = out.x + static_cast<i32>(x);
				u32 weights[PALETTE_SIZE] = {};
				u32 sum = 0;
				for (size_t entry = 0; entry < kept.size(); ++entry) {
					if (kept[entry]) {
						weights[entry] = *kept[entry]->At(sampleX, sampleZ);
						sum += weights[entry];
					}
				}
				const u32 covered = coverage.values.empty() ? 255u : *coverage.At(sampleX, sampleZ);
				for (u32 channel = 0; channel < 4; ++channel) {
					const u32 entry = first + channel;
					u32 value = 0;
					if (sum == 0) {
						value = entry == 0 ? covered : 0;
					} else if (entry < PALETTE_SIZE) {
						value = (weights[entry] * covered + sum / 2) / sum;
					}
					to[static_cast<size_t>(x) * 4 + channel] = static_cast<u8>(std::min(value, 255u));
				}
			}
		}
	}

	void DeriveSurfaceMap(std::span<const Grid<u8>* const> planes, std::span<const u8> layers, const Grid<u8>& holes, Grid<u8>& out) {
		SLT_CORE_ASSERT(out.channels == 1 && planes.size() == layers.size());
		for (u32 z = 0; z < out.height; ++z) {
			const i32 cellZ = out.z + static_cast<i32>(z);
			u8* to = out.At(out.x, cellZ);
			for (u32 x = 0; x < out.width; ++x) {
				const i32 cellX = out.x + static_cast<i32>(x);
				if (!holes.values.empty()) {
					const u8* row = holes.At(cellX, cellZ);
					const u8* next = holes.At(cellX, cellZ + 1);
					if (row[0] + row[1] + next[0] + next[1] > 2 * 255) {
						to[x] = NO_LAYER;
						continue;
					}
				}
				u8 best = 0;
				u32 bestSum = 0;
				for (size_t plane = 0; plane < planes.size(); ++plane) {
					const u8* row = planes[plane]->At(cellX, cellZ);
					const u8* next = planes[plane]->At(cellX, cellZ + 1);
					const u32 sum = row[0] + row[1] + next[0] + next[1];
					if (sum > bestSum) {
						bestSum = sum;
						best = layers[plane];
					}
				}
				to[x] = best;
			}
		}
	}

	void BoxMip(std::span<const u8> source, u32 sourceSide, u32 channels, bool normals, Vector<u8>& out) {
		SLT_CORE_ASSERT(source.size() == static_cast<size_t>(sourceSide) * sourceSide * channels && (!normals || channels == 2));
		const u32 side = std::max(sourceSide / 2, 1u);
		out.resize(static_cast<size_t>(side) * side * channels);
		if (sourceSide == 1) {
			std::memcpy(out.data(), source.data(), source.size());
			return;
		}
		for (u32 z = 0; z < side; ++z) {
			const u8* row = source.data() + static_cast<size_t>(z) * 2 * sourceSide * channels;
			const u8* next = row + static_cast<size_t>(sourceSide) * channels;
			u8* to = out.data() + static_cast<size_t>(z) * side * channels;
			for (u32 x = 0; x < side; ++x) {
				const u8* a = row + static_cast<size_t>(x) * 2 * channels;
				const u8* b = next + static_cast<size_t>(x) * 2 * channels;
				if (normals) {
					Normal sum;
					sum.Add(a, 1.0f);
					sum.Add(a + channels, 1.0f);
					sum.Add(b, 1.0f);
					sum.Add(b + channels, 1.0f);
					sum.Write(to + static_cast<size_t>(x) * channels);
					continue;
				}
				for (u32 channel = 0; channel < channels; ++channel) {
					to[static_cast<size_t>(x) * channels + channel] = static_cast<u8>((a[channel] + a[channels + channel] + b[channel] + b[channels + channel] + 2) / 4);
				}
			}
		}
	}

	void BoxMipRect(const u8* fine, u32 fineSide, u8* coarse, u32 coarseSide, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ, bool normals) {
		for (i32 z = firstZ; z <= lastZ; ++z) {
			for (i32 x = firstX; x <= lastX; ++x) {
				u8* to = coarse + (static_cast<size_t>(z) * coarseSide + static_cast<size_t>(x)) * 4;
				if (fineSide == 1) {
					std::memcpy(to, fine, 4);
					continue;
				}
				const u8* a = fine + (static_cast<size_t>(z) * 2 * fineSide + static_cast<size_t>(x) * 2) * 4;
				const u8* b = a + static_cast<size_t>(fineSide) * 4;
				if (normals) {
					Normal sum;
					sum.Add(a, 1.0f);
					sum.Add(a + 4, 1.0f);
					sum.Add(b, 1.0f);
					sum.Add(b + 4, 1.0f);
					sum.Write(to);
					to[2] = 0;
					to[3] = 255;
					continue;
				}
				for (u32 channel = 0; channel < 4; ++channel) {
					to[channel] = static_cast<u8>((a[channel] + a[4 + channel] + b[channel] + b[4 + channel] + 2) / 4);
				}
			}
		}
	}

} // namespace Shalltear::TerrainTools
