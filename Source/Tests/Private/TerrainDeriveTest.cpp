#include "TestsPCH.h"

#include "Derive/Derive.h"
#include "TerrainFixtures.h"

#include <algorithm>
#include <cmath>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace Shalltear::TerrainTools;

namespace {

	constexpr u32 SIDE = 257;

	Vector<u16> FlatTile(u16 sample) {
		return Vector<u16>(static_cast<size_t>(SIDE) * SIDE, sample);
	}

	const PageNode& Patch(const TilePatches& patches, u32 level, u32 x, u32 z) {
		const u32 count = (SIDE - 1) / (PATCH_CELLS << level);
		return patches.levels[level][static_cast<size_t>(z) * count + x];
	}

	f32 MeasuredError(const Vector<u16>& heights, u32 level, u32 patchX, u32 patchZ) {
		const u32 step = 1u << level;
		const u32 cells = PATCH_CELLS * step;
		f32 worst = 0.0f;
		for (u32 z = 0; z <= cells; ++z) {
			for (u32 x = 0; x <= cells; ++x) {
				const u32 sampleX = patchX * cells + x;
				const u32 sampleZ = patchZ * cells + z;
				const u32 cellX = std::min(x / step, PATCH_CELLS - 1) * step + patchX * cells;
				const u32 cellZ = std::min(z / step, PATCH_CELLS - 1) * step + patchZ * cells;
				const f32 surface = CellHeight(heights[static_cast<size_t>(cellZ) * SIDE + cellX], heights[static_cast<size_t>(cellZ) * SIDE + cellX + step],
											   heights[static_cast<size_t>(cellZ + step) * SIDE + cellX],
											   heights[static_cast<size_t>(cellZ + step) * SIDE + cellX + step],
											   static_cast<f32>(sampleX - cellX) / static_cast<f32>(step),
											   static_cast<f32>(sampleZ - cellZ) / static_cast<f32>(step));
				worst = std::max(worst, std::abs(surface - static_cast<f32>(heights[static_cast<size_t>(sampleZ) * SIDE + sampleX])));
			}
		}
		return worst;
	}

} // anonymous namespace

TEST(TerrainDeriveTest, LevelIsEachSecondSample) {
	Grid<u16> fine;
	fine.Reset(-4, 10, 9, 9);
	for (i32 z = 0; z < 9; ++z) {
		for (i32 x = 0; x < 9; ++x) {
			*fine.At(-4 + x, 10 + z) = static_cast<u16>(z * 100 + x);
		}
	}
	Grid<u16> coarse;
	coarse.Reset(-2, 5, 5, 5);
	DecimateHeights(fine, coarse);
	for (i32 z = 0; z < 5; ++z) {
		for (i32 x = 0; x < 5; ++x) {
			EXPECT_EQ(*coarse.At(-2 + x, 5 + z), z * 200 + x * 2);
		}
	}

	Grid<u16> level0;
	level0.Reset(0, 0, 513, 513);
	for (i32 z = 0; z < 513; ++z) {
		for (i32 x = 0; x < 513; ++x) {
			*level0.At(x, z) = static_cast<u16>(z * 64 + x);
		}
	}
	Vector<u16> page(PAGE_SAMPLE_COUNT);
	ExtractPageHeights(level0, 1, 0, 0, page);
	EXPECT_EQ(page[0], 0);
	EXPECT_EQ(page[3], 6);
	EXPECT_EQ(page[static_cast<size_t>(5) * PAGE_SAMPLES + 3], 5 * 2 * 64 + 6);
	EXPECT_EQ(page[PAGE_SAMPLE_COUNT - 1], 512 * 64 + 512);

	ExtractPageHeights(level0, 0, 1, 1, page);
	EXPECT_EQ(page[0], 256 * 64 + 256);
	EXPECT_EQ(page[PAGE_SAMPLES + 2], 257 * 64 + 258);
}

TEST(TerrainDeriveTest, NormalOfAKnownSlope) {
	Grid<u16> heights;
	heights.Reset(-1, -1, 6, 6);
	for (i32 z = -1; z < 5; ++z) {
		for (i32 x = -1; x < 5; ++x) {
			*heights.At(x, z) = static_cast<u16>(1000 + x * 64);
		}
	}
	Grid<u8> normals;
	normals.Reset(0, 0, 4, 4, 2);
	DeriveNormals(heights, 1.0f, 1.0f / 64.0f, normals);
	for (i32 z = 0; z < 4; ++z) {
		for (i32 x = 0; x < 4; ++x) {
			EXPECT_EQ(normals.At(x, z)[0], 37);
			EXPECT_EQ(normals.At(x, z)[1], 128);
		}
	}

	DeriveNormals(heights, 2.0f, 1.0f / 64.0f, normals);
	const f32 expected = -0.5f / std::sqrt(1.25f);
	EXPECT_EQ(normals.At(1, 1)[0], std::lround((expected * 0.5f + 0.5f) * 255.0f));

	for (i32 z = -1; z < 5; ++z) {
		for (i32 x = -1; x < 5; ++x) {
			*heights.At(x, z) = static_cast<u16>(1000 + z * 64);
		}
	}
	DeriveNormals(heights, 1.0f, 1.0f / 64.0f, normals);
	EXPECT_EQ(normals.At(2, 2)[0], 128);
	EXPECT_EQ(normals.At(2, 2)[1], 37);

	Grid<u8> fine;
	fine.Reset(-1, -1, 7, 7, 2);
	for (i32 z = -1; z < 6; ++z) {
		for (i32 x = -1; x < 6; ++x) {
			fine.At(x, z)[0] = 37;
			fine.At(x, z)[1] = 128;
		}
	}
	Grid<u8> coarse;
	coarse.Reset(0, 0, 3, 3, 2);
	DownsampleNormals(fine, coarse);
	EXPECT_EQ(coarse.At(1, 1)[0], 37);
	EXPECT_EQ(coarse.At(1, 1)[1], 128);

	fine.At(2, 2)[0] = 255;
	fine.At(2, 2)[1] = 128;
	DownsampleNormals(fine, coarse);
	EXPECT_GT(coarse.At(1, 1)[0], 37);
	EXPECT_EQ(coarse.At(0, 0)[0], 37);
	EXPECT_EQ(coarse.At(2, 2)[0], 37);
}

TEST(TerrainDeriveTest, NodeErrorOfARidge) {
	Vector<u16> heights = FlatTile(1000);
	for (u32 z = 0; z < SIDE; ++z) {
		heights[static_cast<size_t>(z) * SIDE + 33] = 1010;
	}
	TilePatches patches;
	DeriveTilePatches(heights, 1, patches);
	ASSERT_EQ(patches.levelCount, 4u);
	ASSERT_EQ(patches.levels[0].size(), 64u);
	ASSERT_EQ(patches.levels[1].size(), 16u);
	ASSERT_EQ(patches.levels[3].size(), 1u);

	EXPECT_EQ(Patch(patches, 0, 1, 0).error, 0);
	EXPECT_EQ(Patch(patches, 0, 1, 0).lowest, 1000);
	EXPECT_EQ(Patch(patches, 0, 1, 0).highest, 1010);
	EXPECT_EQ(Patch(patches, 0, 0, 0).highest, 1000);
	EXPECT_EQ(Patch(patches, 1, 0, 0).error, 10);
	EXPECT_EQ(Patch(patches, 1, 0, 0).highest, 1010);
	EXPECT_EQ(Patch(patches, 1, 1, 0).error, 0);
	EXPECT_EQ(Patch(patches, 2, 0, 0).error, 10);
	EXPECT_EQ(Patch(patches, 3, 0, 0).error, 10);

	heights = FlatTile(1000);
	for (u32 z = 0; z < SIDE; ++z) {
		heights[static_cast<size_t>(z) * SIDE + 32] = 1009;
	}
	DeriveTilePatches(heights, 1, patches);
	EXPECT_EQ(Patch(patches, 1, 0, 0).error, 5);
	EXPECT_EQ(Patch(patches, 1, 1, 0).error, 0);
	EXPECT_EQ(Patch(patches, 2, 0, 0).error, 7);
	EXPECT_EQ(Patch(patches, 0, 0, 0).highest, 1009);
	EXPECT_EQ(Patch(patches, 0, 1, 0).highest, 1009);

	TerrainTools::TileData model;
	TerrainTest::FillModelTile(model, TerrainTest::ModelGrid(1), 1, 2);
	DeriveTilePatches(model.heights, 1, patches);
	u32 nonZero = 0;
	for (u32 level = 1; level < patches.levelCount; ++level) {
		const u32 count = (SIDE - 1) / (PATCH_CELLS << level);
		for (u32 z = 0; z < count; ++z) {
			for (u32 x = 0; x < count; ++x) {
				const f32 measured = MeasuredError(model.heights, level, x, z);
				const u16 stored = Patch(patches, level, x, z).error;
				EXPECT_GE(static_cast<f32>(stored) + 0.01f, measured);
				EXPECT_LT(static_cast<f32>(stored), measured + 1.01f);
				nonZero += stored > 0 ? 1u : 0u;
			}
		}
	}
	EXPECT_GT(nonZero, 10u);

	PageNode nodes[PAGE_NODE_COUNT];
	GetPageNodes(patches, 0, 0, 0, nodes);
	EXPECT_EQ(nodes[0].error, Patch(patches, 3, 0, 0).error);
	EXPECT_EQ(nodes[NodeIndex(1, 1, 0)].error, Patch(patches, 2, 1, 0).error);
	EXPECT_EQ(nodes[NodeIndex(2, 3, 1)].error, Patch(patches, 1, 3, 1).error);
	EXPECT_EQ(nodes[NodeIndex(3, 5, 7)].lowest, Patch(patches, 0, 5, 7).lowest);
	EXPECT_EQ(nodes[NodeIndex(3, 5, 7)].error, 0);
	EXPECT_EQ(NodeIndex(3, 7, 7), PAGE_NODE_COUNT - 1);
}

TEST(TerrainDeriveTest, RoughUpdateNeverUnderstates) {
	TerrainTools::TileData model;
	TerrainTest::FillModelTile(model, TerrainTest::ModelGrid(1), 1, 2);
	Vector<u16> heights = model.heights;
	TilePatches patches;
	DeriveTilePatches(heights, 1, patches);
	const auto expectCovers = [&](const TilePatches& rough, const char* when) {
		TilePatches exact;
		DeriveTilePatches(heights, 1, exact);
		u32 above = 0;
		for (u32 level = 0; level < exact.levelCount; ++level) {
			for (size_t at = 0; at < exact.levels[level].size(); ++at) {
				const PageNode& got = rough.levels[level][at];
				const PageNode& want = exact.levels[level][at];
				EXPECT_EQ(got.lowest, want.lowest) << when << " level " << level << " node " << at;
				EXPECT_EQ(got.highest, want.highest) << when << " level " << level << " node " << at;
				EXPECT_GE(got.error, want.error) << when << " level " << level << " node " << at;
				above += got.error > want.error ? 1u : 0u;
			}
		}
		return above;
	};

	for (u32 z = 100; z <= 140; ++z) {
		for (u32 x = 60; x <= 90; ++x) {
			heights[static_cast<size_t>(z) * SIDE + x] = static_cast<u16>(heights[static_cast<size_t>(z) * SIDE + x] + 400 + (x * 37 + z * 11) % 90);
		}
	}
	UpdateTilePatches(heights, 60, 100, 90, 140, patches, true);
	expectCovers(patches, "raised");
	for (u32 z = 100; z <= 140; ++z) {
		for (u32 x = 60; x <= 90; ++x) {
			heights[static_cast<size_t>(z) * SIDE + x] = model.heights[static_cast<size_t>(z) * SIDE + x];
		}
	}
	UpdateTilePatches(heights, 60, 100, 90, 140, patches, true);
	EXPECT_GT(expectCovers(patches, "put back"), 0u);
	UpdateTilePatches(heights, 60, 100, 90, 140, patches);
	EXPECT_EQ(expectCovers(patches, "exact"), 0u);
}

TEST(TerrainDeriveTest, ParentErrorCoversWorseChild) {
	Vector<u16> heights = FlatTile(1000);
	const u16 pattern[4] = {1000, 990, 1010, 990};
	for (u32 z = 0; z < SIDE; ++z) {
		for (u32 x = 0; x < SIDE; ++x) {
			heights[static_cast<size_t>(z) * SIDE + x] = pattern[x % 4];
		}
	}
	TilePatches patches;
	DeriveTilePatches(heights, 1, patches);
	EXPECT_EQ(Patch(patches, 1, 0, 0).error, 15);
	EXPECT_NEAR(MeasuredError(heights, 2, 0, 0), 10.0f, 0.01f);
	EXPECT_EQ(Patch(patches, 2, 0, 0).error, 15);
	EXPECT_EQ(Patch(patches, 3, 0, 0).error, 15);
}

TEST(TerrainDeriveTest, ErrorIsOfTheTriangleSurface) {
	const auto corner = [](u32 x, u32 z) { return x == 4 && z == 4 ? 1040.0f : 1000.0f; };
	Vector<u16> heights = FlatTile(1000);
	for (u32 z = 0; z < SIDE; ++z) {
		for (u32 x = 0; x < SIDE; ++x) {
			const u32 cellX = std::min(x / 4, (SIDE - 1) / 4 - 1) * 4;
			const u32 cellZ = std::min(z / 4, (SIDE - 1) / 4 - 1) * 4;
			const f32 height = CellHeight(corner(cellX, cellZ), corner(cellX + 4, cellZ), corner(cellX, cellZ + 4), corner(cellX + 4, cellZ + 4),
										  static_cast<f32>(x - cellX) / 4.0f, static_cast<f32>(z - cellZ) / 4.0f);
			heights[static_cast<size_t>(z) * SIDE + x] = static_cast<u16>(std::lround(height));
		}
	}
	EXPECT_EQ(heights[static_cast<size_t>(1) * SIDE + 1], 1000);
	EXPECT_EQ(heights[static_cast<size_t>(3) * SIDE + 3], 1020);
	EXPECT_EQ(heights[static_cast<size_t>(4) * SIDE + 4], 1040);
	EXPECT_EQ(heights[static_cast<size_t>(5) * SIDE + 5], 1020);
	EXPECT_EQ(heights[static_cast<size_t>(4) * SIDE + 5], 1030);

	TilePatches patches;
	DeriveTilePatches(heights, 1, patches);
	EXPECT_EQ(Patch(patches, 1, 0, 0).error, 0);
	EXPECT_EQ(Patch(patches, 2, 0, 0).error, 0);
	EXPECT_EQ(Patch(patches, 3, 0, 0).error, 40);
	EXPECT_EQ(Patch(patches, 0, 0, 0).highest, 1040);
}

TEST(TerrainDeriveTest, NinthLayerIsDropped) {
	u64 sums[12] = {50, 900, 0, 800, 700, 600, 500, 400, 300, 200, 100, 0};
	u8 palette[PALETTE_SIZE];
	EXPECT_EQ(PickPalette(sums, palette), 8u);
	const u8 expected[PALETTE_SIZE] = {1, 3, 4, 5, 6, 7, 8, 9};
	for (u32 entry = 0; entry < PALETTE_SIZE; ++entry) {
		EXPECT_EQ(palette[entry], expected[entry]);
	}

	u64 few[4] = {0, 7, 7, 0};
	EXPECT_EQ(PickPalette(few, palette), 2u);
	EXPECT_EQ(palette[0], 1);
	EXPECT_EQ(palette[1], 2);
	EXPECT_EQ(palette[2], NO_LAYER);
	EXPECT_EQ(palette[7], NO_LAYER);

	Grid<u8> planes[PALETTE_SIZE];
	const Grid<u8>* kept[PALETTE_SIZE];
	const u8 weights[PALETTE_SIZE] = {80, 40, 20, 20, 10, 10, 10, 10};
	for (u32 entry = 0; entry < PALETTE_SIZE; ++entry) {
		planes[entry].Reset(0, 0, 2, 1);
		*planes[entry].At(0, 0) = weights[entry];
		kept[entry] = &planes[entry];
	}
	Grid<u8> coverage;
	Grid<u8> packed;
	Grid<u8> wide;
	packed.Reset(0, 0, 2, 1, 4);
	wide.Reset(0, 0, 2, 1, 4);
	PackWeights(kept, coverage, 0, packed);
	PackWeights(kept, coverage, 4, wide);
	u32 sum = 0;
	for (u32 channel = 0; channel < 4; ++channel) {
		sum += packed.At(0, 0)[channel] + wide.At(0, 0)[channel];
	}
	EXPECT_NEAR(static_cast<f32>(sum), 255.0f, 4.0f);
	EXPECT_EQ(packed.At(0, 0)[0], (80 * 255 + 100) / 200);
	EXPECT_EQ(wide.At(0, 0)[3], (10 * 255 + 100) / 200);
	EXPECT_EQ(packed.At(1, 0)[0], 255);
	EXPECT_EQ(packed.At(1, 0)[1], 0);
	EXPECT_EQ(wide.At(1, 0)[0], 0);
}

TEST(TerrainDeriveTest, HoleZeroesWeights) {
	Grid<u8> first;
	Grid<u8> second;
	first.Reset(0, 0, 3, 1);
	second.Reset(0, 0, 3, 1);
	for (i32 x = 0; x < 3; ++x) {
		*first.At(x, 0) = 153;
		*second.At(x, 0) = 102;
	}
	const Grid<u8>* kept[2] = {&first, &second};
	Grid<u8> coverage;
	coverage.Reset(0, 0, 3, 1);
	*coverage.At(0, 0) = 255;
	*coverage.At(1, 0) = 0;
	*coverage.At(2, 0) = 100;
	Grid<u8> packed;
	packed.Reset(0, 0, 3, 1, 4);
	PackWeights(kept, coverage, 0, packed);
	EXPECT_EQ(packed.At(0, 0)[0], 153);
	EXPECT_EQ(packed.At(0, 0)[1], 102);
	EXPECT_EQ(packed.At(0, 0)[2], 0);
	EXPECT_EQ(packed.At(1, 0)[0], 0);
	EXPECT_EQ(packed.At(1, 0)[1], 0);
	EXPECT_EQ(packed.At(2, 0)[0], 60);
	EXPECT_EQ(packed.At(2, 0)[1], 40);

	Grid<u8> fine;
	fine.Reset(-1, -1, 5, 5);
	for (u8& value : fine.values) {
		value = 255;
	}
	*fine.At(2, 2) = 0;
	Grid<u8> coarse;
	coarse.Reset(0, 0, 2, 2);
	DownsamplePlane(fine, coarse);
	EXPECT_EQ(*coarse.At(0, 0), 255);
	EXPECT_EQ(*coarse.At(1, 1), (255 * 12 + 8) / 16);
}

TEST(TerrainDeriveTest, SurfaceMapTakesTheLargestLayer) {
	Grid<u8> grass;
	Grid<u8> rock;
	Grid<u8> holes;
	grass.Reset(0, 0, 4, 2);
	rock.Reset(0, 0, 4, 2);
	holes.Reset(0, 0, 4, 2);
	for (i32 z = 0; z < 2; ++z) {
		*grass.At(0, z) = 255;
		*grass.At(1, z) = 200;
		*rock.At(1, z) = 55;
		*rock.At(2, z) = 255;
		*rock.At(3, z) = 255;
	}
	*holes.At(2, 0) = 255;
	*holes.At(2, 1) = 255;
	*holes.At(3, 0) = 255;
	const Grid<u8>* planes[2] = {&grass, &rock};
	const u8 layers[2] = {3, 5};
	Grid<u8> surface;
	surface.Reset(0, 0, 3, 1);
	DeriveSurfaceMap(planes, layers, holes, surface);
	EXPECT_EQ(*surface.At(0, 0), 3);
	EXPECT_EQ(*surface.At(1, 0), 5);
	EXPECT_EQ(*surface.At(2, 0), NO_LAYER);

	*holes.At(3, 0) = 0;
	DeriveSurfaceMap(planes, layers, holes, surface);
	EXPECT_EQ(*surface.At(2, 0), 5);

	Grid<u8> none;
	DeriveSurfaceMap({}, {}, none, surface);
	EXPECT_EQ(*surface.At(1, 0), 0);
}

TEST(TerrainDeriveTest, FarPageIsItsChildrenDecimated) {
	const auto sample = [](u32 x, u32 z) { return static_cast<u16>(2000 + x * 3 + z * 5 + ((x / 2 + z / 2) % 7 == 0 ? 40 : 0)); };
	Vector<u16> children[4];
	PageNode childNodes[4][PAGE_NODE_COUNT];
	const u16* heights[4];
	const PageNode* nodes[4];
	for (u32 child = 0; child < 4; ++child) {
		children[child].resize(PAGE_SAMPLE_COUNT);
		for (u32 z = 0; z < PAGE_SAMPLES; ++z) {
			for (u32 x = 0; x < PAGE_SAMPLES; ++x) {
				children[child][static_cast<size_t>(z) * PAGE_SAMPLES + x] = sample((child & 1) * PAGE_CELLS + x, (child >> 1) * PAGE_CELLS + z);
			}
		}
		TilePatches patches;
		DeriveTilePatches(children[child], 1, patches);
		GetPageNodes(patches, 0, 0, 0, childNodes[child]);
		heights[child] = children[child].data();
		nodes[child] = childNodes[child];
	}

	Vector<u16> parent(PAGE_SAMPLE_COUNT);
	ComposeParentHeights(heights, parent);
	for (u32 z = 0; z < PAGE_SAMPLES; z += 5) {
		for (u32 x = 0; x < PAGE_SAMPLES; x += 3) {
			EXPECT_EQ(parent[static_cast<size_t>(z) * PAGE_SAMPLES + x], sample(x * 2, z * 2));
		}
	}

	PageNode parentNodes[PAGE_NODE_COUNT];
	DeriveParentNodes(parent, heights, nodes, parentNodes);
	const PageNode& leaf = parentNodes[NodeIndex(3, 5, 2)];
	const PageNode& under = childNodes[1][NodeIndex(3, 2, 4)];
	EXPECT_LE(leaf.lowest, under.lowest);
	EXPECT_GE(leaf.highest, under.highest);
	EXPECT_GE(leaf.error, 1);
	EXPECT_GE(parentNodes[0].error, leaf.error);

	Vector<u16> whole(static_cast<size_t>(513) * 513);
	for (u32 z = 0; z < 513; ++z) {
		for (u32 x = 0; x < 513; ++x) {
			whole[static_cast<size_t>(z) * 513 + x] = sample(x, z);
		}
	}
	TilePatches exact;
	DeriveTilePatches(whole, 2, exact);
	PageNode exactNodes[PAGE_NODE_COUNT];
	GetPageNodes(exact, 1, 0, 0, exactNodes);
	for (u32 node = 0; node < PAGE_NODE_COUNT; ++node) {
		EXPECT_EQ(parentNodes[node].lowest, exactNodes[node].lowest);
		EXPECT_EQ(parentNodes[node].highest, exactNodes[node].highest);
		EXPECT_GE(parentNodes[node].error, exactNodes[node].error);
	}

	heights[3] = nullptr;
	nodes[3] = nullptr;
	ComposeParentHeights(heights, parent);
	EXPECT_EQ(parent[static_cast<size_t>(10) * PAGE_SAMPLES + 200], sample(400, 20));
	EXPECT_EQ(parent[static_cast<size_t>(200) * PAGE_SAMPLES + 200], sample(256, 400));
	EXPECT_EQ(parent[static_cast<size_t>(200) * PAGE_SAMPLES + 128], sample(256, 400));
	DeriveParentNodes(parent, heights, nodes, parentNodes);
	EXPECT_TRUE(parentNodes[NodeIndex(3, 6, 6)].IsEmpty());
	EXPECT_TRUE(parentNodes[NodeIndex(1, 1, 1)].IsEmpty());
	EXPECT_FALSE(parentNodes[NodeIndex(3, 1, 6)].IsEmpty());
	EXPECT_FALSE(parentNodes[0].IsEmpty());
}

TEST(TerrainDeriveTest, MipHalvesEachSide) {
	Vector<u8> texture(static_cast<size_t>(6) * 6 * 4, 0);
	for (u32 texel = 0; texel < 36; ++texel) {
		texture[static_cast<size_t>(texel) * 4] = static_cast<u8>(texel % 6 < 2 ? 100 : 40);
		texture[static_cast<size_t>(texel) * 4 + 3] = 255;
	}
	Vector<u8> mip;
	BoxMip(texture, 6, 4, false, mip);
	ASSERT_EQ(mip.size(), static_cast<size_t>(3) * 3 * 4);
	EXPECT_EQ(mip[0], 100);
	EXPECT_EQ(mip[4], 40);
	EXPECT_EQ(mip[3], 255);

	Vector<u8> odd(static_cast<size_t>(17) * 17 * 2, 128);
	BoxMip(odd, 17, 2, true, mip);
	ASSERT_EQ(mip.size(), static_cast<size_t>(8) * 8 * 2);
	EXPECT_EQ(mip[0], 128);
	EXPECT_EQ(mip[1], 128);

	Vector<u8> one(2, 37);
	BoxMip(one, 1, 2, true, mip);
	ASSERT_EQ(mip.size(), 2u);
	EXPECT_EQ(mip[0], 37);
}
