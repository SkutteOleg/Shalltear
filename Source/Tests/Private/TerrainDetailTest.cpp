#include "TestsPCH.h"

#include "Details/DetailPlanes.h"
#include "Tiles/TileFile.h"

#ifndef SHALLTEAR_SHARED
#include "Details/DetailGeneration.h"
#endif

#include <algorithm>
#include <array>
#include <cstring>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;

#ifndef SHALLTEAR_SHARED

namespace {

	constexpr u32 PATCH_X = 2;
	constexpr u32 PATCH_Z = 5;

	struct PageInputs {
		Vector<u16> heights{GetMemoryResource(MemTag::Scene)};
		Vector<u8> surface{GetMemoryResource(MemTag::Scene)};
		Vector<u8> density{GetMemoryResource(MemTag::Scene)};

		explicit PageInputs(u8 fill) {
			heights.resize(PAGE_SAMPLE_COUNT);
			for (u32 z = 0; z < PAGE_SAMPLES; ++z) {
				for (u32 x = 0; x < PAGE_SAMPLES; ++x) {
					heights[static_cast<size_t>(z) * PAGE_SAMPLES + x] = static_cast<u16>(16384 + (x * 37 + z * 11) % 500);
				}
			}
			density.assign(PAGE_SAMPLE_COUNT, fill);
		}

		DetailInputs View() const { return DetailInputs{PageKey{3, -2, 0}, heights, surface, density}; }
	};

	TerrainGrid Grid() {
		TerrainGrid grid;
		grid.spacing = 1.0f;
		grid.heightBase = -128.0f;
		grid.heightStep = 1.0f / 128.0f;
		grid.tilePages = 4;
		return grid;
	}

	DetailRule Rule(f32 density) {
		DetailRule rule;
		rule.density = density;
		rule.seed = 7;
		rule.kind = 1;
		return rule;
	}

	u64 HashOf(std::span<const GPUDetailInstance> instances) {
		u64 hash = 0xCBF29CE484222325ull;
		const auto* bytes = reinterpret_cast<const u8*>(instances.data());
		for (size_t at = 0; at < instances.size_bytes(); ++at) {
			hash = (hash ^ bytes[at]) * 0x100000001B3ull;
		}
		return hash;
	}

	Vector<GPUDetailInstance> Generate(const PageInputs& page, f32 density) {
		Vector<GPUDetailInstance> out{GetMemoryResource(MemTag::Scene)};
		GenerateDetailPatch(page.View(), Grid(), PATCH_X, PATCH_Z, Rule(density), out);
		return out;
	}

} // anonymous namespace

TEST(TerrainDetailTest, SameInputsGiveTheSameInstances) {
	const PageInputs page(255);
	const Vector<GPUDetailInstance> first = Generate(page, 4.0f);
	const Vector<GPUDetailInstance> second = Generate(page, 4.0f);
	ASSERT_FALSE(first.empty());
	ASSERT_EQ(first.size(), second.size());
	EXPECT_EQ(std::memcmp(first.data(), second.data(), first.size() * sizeof(GPUDetailInstance)), 0);
	EXPECT_EQ(HashOf(first), 0xE66D72C8CD2754B5ull);
}

TEST(TerrainDetailTest, ZeroDensityGivesNone) {
	const PageInputs page(0);
	EXPECT_TRUE(Generate(page, 4.0f).empty());
}

TEST(TerrainDetailTest, FullDensityGivesTheKindsDensity) {
	const PageInputs page(255);
	const Vector<GPUDetailInstance> instances = Generate(page, 4.0f);
	const f32 expected = 4.0f * static_cast<f32>(DETAIL_PATCH_CELLS * DETAIL_PATCH_CELLS);
	const f32 count = static_cast<f32>(CountDetailInstances(instances));
	EXPECT_NEAR(count, expected, expected * 0.02f);
}

TEST(TerrainDetailTest, NoInstanceInAHole) {
	PageInputs page(255);
	page.surface.assign(static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS, u8{0});
	const u32 firstX = PATCH_X * DETAIL_PATCH_CELLS;
	const u32 firstZ = PATCH_Z * DETAIL_PATCH_CELLS;
	for (u32 z = firstZ + 4; z < firstZ + 14; ++z) {
		for (u32 x = firstX + 6; x < firstX + 16; ++x) {
			page.surface[static_cast<size_t>(z) * PAGE_CELLS + x] = NO_LAYER;
		}
	}
	const Vector<GPUDetailInstance> instances = Generate(page, 4.0f);
	u32 inHole = 0;
	u32 outside = 0;
	for (const GPUDetailInstance& instance : instances) {
		if ((instance.flags & DETAIL_FLAG_EMPTY) != 0) {
			continue;
		}
		const u32 cellX = instance.x / DETAIL_PLACE_STEPS;
		const u32 cellZ = instance.z / DETAIL_PLACE_STEPS;
		const bool hole = cellX >= 6 && cellX < 16 && cellZ >= 4 && cellZ < 14;
		inHole += hole ? 1u : 0u;
		outside += hole ? 0u : 1u;
	}
	EXPECT_EQ(inHole, 0u);
	EXPECT_GT(outside, 3000u);
}

TEST(TerrainDetailTest, ThresholdsAreUniform) {
	const PageInputs page(255);
	const Vector<GPUDetailInstance> instances = Generate(page, 16.0f);
	std::array<u32, 16> bins{};
	u32 live = 0;
	for (const GPUDetailInstance& instance : instances) {
		if ((instance.flags & DETAIL_FLAG_EMPTY) == 0) {
			++bins[instance.threshold >> 4];
			++live;
		}
	}
	ASSERT_GT(live, 10000u);
	const f32 mean = static_cast<f32>(live) / static_cast<f32>(bins.size());
	for (const u32 count : bins) {
		EXPECT_NEAR(static_cast<f32>(count), mean, mean * 0.1f);
	}
}

TEST(TerrainDetailTest, ChunksAreInThresholdOrder) {
	const PageInputs page(255);
	const Vector<GPUDetailInstance> instances = Generate(page, 4.0f);
	ASSERT_FALSE(instances.empty());
	EXPECT_EQ(instances.size() % DETAIL_CHUNK, 0u);
	const u32 live = CountDetailInstances(instances);
	for (size_t at = 1; at < live; ++at) {
		EXPECT_LE(instances[at - 1].threshold, instances[at].threshold) << at;
	}
	for (size_t at = live; at < instances.size(); ++at) {
		EXPECT_NE(instances[at].flags & DETAIL_FLAG_EMPTY, 0) << at;
	}
}

#endif

TEST(TerrainDetailTest, TileChunkRoundTrips) {
	TerrainTools::TileData tile;
	TerrainTools::MakeFlatTile(tile, 1, 2, -1, 20000);
	const size_t samples = static_cast<size_t>(tile.GetSide()) * tile.GetSide();
	TerrainTools::TileDetailDensity& plane = tile.details.emplace_back();
	plane.kind = 3;
	plane.density.resize(samples);
	for (size_t at = 0; at < samples; ++at) {
		plane.density[at] = static_cast<u8>(at % 97 < 40 ? 0 : at % 251);
	}
	Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
	TerrainTools::EncodeTile(tile, bytes);
	TerrainTools::TileData read;
	str error;
	ASSERT_TRUE(TerrainTools::DecodeTile(bytes, read, error)) << error;
	ASSERT_EQ(read.details.size(), 1u);
	EXPECT_EQ(read.details[0].kind, 3);
	EXPECT_EQ(read.details[0].density, plane.density);
	EXPECT_TRUE(read.unknown.empty());
}

TEST(TerrainDetailTest, PagePlanesRoundTrip) {
	PageDetailPlane constant;
	constant.kind = 0;
	constant.density.assign(PAGE_SAMPLE_COUNT, u8{0});
	std::fill(constant.density.begin(), constant.density.begin() + PAGE_SAMPLES * 40, u8{90});
	PageDetailPlane varied;
	varied.kind = 5;
	varied.density.resize(PAGE_SAMPLE_COUNT);
	for (size_t at = 0; at < varied.density.size(); ++at) {
		varied.density[at] = static_cast<u8>((at * 7) % 256);
	}
	Vector<PageDetailPlane> planes{GetMemoryResource(MemTag::Scene)};
	planes.push_back(constant);
	planes.push_back(varied);
	Vector<u8> bytes{GetMemoryResource(MemTag::Scene)};
	EncodeDetailPlanes(planes, bytes);
	Vector<PageDetailPlane> read{GetMemoryResource(MemTag::Scene)};
	ASSERT_TRUE(DecodeDetailPlanes(bytes, read));
	ASSERT_EQ(read.size(), 2u);
	EXPECT_EQ(read[0].kind, 0);
	EXPECT_EQ(read[0].density, constant.density);
	EXPECT_EQ(read[1].kind, 5);
	EXPECT_EQ(read[1].density, varied.density);
	bytes.pop_back();
	EXPECT_FALSE(DecodeDetailPlanes(bytes, read));
}
