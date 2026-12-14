#include "TestsPCH.h"

#include "TerrainFixtures.h"

#include "Derive/PageTextures.h"
#include "FarCache/FarCache.h"
#include "Sources/TileReader.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::TerrainTools;
using namespace TerrainTest;

namespace {

	constexpr i32 SIDE = 8;

	struct Built {
		std::filesystem::path folder;
		Vector<TileFile> files{GetMemoryResource(MemTag::Scene)};
		TerrainImpl::TerrainGrid grid = ModelGrid(1);
		Path cache;
	};

	Built WriteTerrain(const char* name, bool planes = false) {
		Built built;
		built.folder = MakeTerrainScratch(name);
		built.files = WriteTileFiles(built.folder, built.grid, 0, 0, SIDE, SIDE, planes);
		built.cache = Path((built.folder / "terrain.slterrainfar").generic_string());
		return built;
	}

	void Rewrite(const Built& built, i32 tileX, i32 tileZ, bool flat) {
		TileData tile;
		FillModelTile(tile, built.grid, tileX, tileZ, flat);
		str error;
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		ASSERT_TRUE(SaveTile(Path((built.folder / TileFileName(tileX, tileZ)).generic_string()), tile, error)) << error;
	}

	i32 Readers(i32 first, i32 last, i32 count, i32& outFirst) {
		outFirst = std::max(0, FloorDivide(first - 1, 2));
		const i32 lastParent = std::min(count - 1, FloorDivide(last + 1, 2));
		return lastParent - outFirst + 1;
	}

} // anonymous namespace

TEST(TerrainFarCacheTest, BuildsFromTiles) {
	Built built = WriteTerrain("far_build");
	ASSERT_EQ(built.files.size(), static_cast<size_t>(SIDE * SIDE));
	TileReader reader(built.grid, built.files, 16);
	FarCache cache(reader, built.cache);
	ASSERT_TRUE(cache.Update());
	EXPECT_EQ(cache.GetTopLevel(), 2u);
	EXPECT_EQ(cache.GetStats().pages, 20u);
	EXPECT_EQ(cache.GetStats().built, 20u);

	const TerrainImpl::PageKey key{1, 1, 1};
	TerrainImpl::PageData page;
	ASSERT_TRUE(cache.Read(key, page));
	ASSERT_EQ(page.heights.size(), static_cast<size_t>(TerrainImpl::PAGE_SAMPLE_COUNT));
	u16 lowest = 0xFFFF;
	u16 highest = 0;
	for (u32 z = 0; z < TerrainImpl::PAGE_SAMPLES; ++z) {
		for (u32 x = 0; x < TerrainImpl::PAGE_SAMPLES; ++x) {
			const u16 expected = ModelSample(built.grid, 512 + static_cast<i64>(x) * 2, 512 + static_cast<i64>(z) * 2);
			ASSERT_EQ(page.heights[static_cast<size_t>(z) * TerrainImpl::PAGE_SAMPLES + x], expected) << x << ", " << z;
		}
	}
	for (i64 z = 512; z <= 1024; ++z) {
		for (i64 x = 512; x <= 1024; ++x) {
			lowest = std::min(lowest, ModelSample(built.grid, x, z));
			highest = std::max(highest, ModelSample(built.grid, x, z));
		}
	}
	EXPECT_EQ(page.nodes[0].lowest, lowest);
	EXPECT_EQ(page.nodes[0].highest, highest);
	EXPECT_EQ(page.normals.size(), TerrainImpl::PAGE_TEXTURE_BYTES);

	Grid<u16> heights;
	str error;
	ASSERT_TRUE(reader.ReadHeights(PageNormalHeights(key.level, key.x, key.z), heights, error)) << error;
	Grid<u8> direct;
	DerivePageNormals(heights, key.level, key.x, key.z, built.grid.spacing, built.grid.heightStep, direct);
	PageTexels cached;
	ASSERT_TRUE(cache.ReadTexels(key, cached));
	EXPECT_TRUE(cached.normals.values == direct.values);
	std::filesystem::remove_all(built.folder);
}

TEST(TerrainFarCacheTest, FarWeightsMatchTheirTiles) {
	Built built = WriteTerrain("far_weights", true);
	ASSERT_EQ(built.files.size(), static_cast<size_t>(SIDE * SIDE));
	TileReader reader(built.grid, built.files, 16);
	FarCache cache(reader, built.cache);
	ASSERT_TRUE(cache.Update());

	const auto direct = [&](TerrainImpl::PageKey key, TerrainImpl::PageData& page, Grid<u8>& texels, Grid<u8>& wide) {
		const SampleRect rect = PageWeightSamples(key.level, key.x, key.z);
		Vector<u16> layers{GetMemoryResource(MemTag::Scene)};
		str error;
		ASSERT_TRUE(reader.ListPlanes(rect, layers, error)) << error;
		Vector<Grid<u8>> planes{GetMemoryResource(MemTag::Scene)};
		Vector<u16> ids{GetMemoryResource(MemTag::Scene)};
		Grid<u8> holes;
		for (const u16 layer : layers) {
			Grid<u8> plane;
			ASSERT_TRUE(reader.ReadPlane(rect, layer, plane, error)) << error;
			if (layer == HOLE_PLANE) {
				holes = std::move(plane);
				continue;
			}
			planes.push_back(std::move(plane));
			ids.push_back(layer);
		}
		Vector<const Grid<u8>*> pointers{GetMemoryResource(MemTag::Scene)};
		for (const Grid<u8>& plane : planes) {
			pointers.push_back(&plane);
		}
		DerivePageWeights(pointers, ids, holes, key.level, key.x, key.z, page, &texels, &wide);
	};

	const TerrainImpl::PageKey levelOne{1, 1, 1};
	TerrainImpl::PageData expected;
	Grid<u8> expectedTexels;
	Grid<u8> expectedWide;
	direct(levelOne, expected, expectedTexels, expectedWide);
	TerrainImpl::PageData page;
	ASSERT_TRUE(cache.Read(levelOne, page));
	EXPECT_TRUE(std::equal(std::begin(page.palette), std::end(page.palette), std::begin(expected.palette)));
	PageTexels cached;
	ASSERT_TRUE(cache.ReadTexels(levelOne, cached));
	ASSERT_EQ(cached.weights.values.size(), expectedTexels.values.size());
	u32 differing = 0;
	for (u32 z = 16; z < 256; ++z) {
		for (u32 x = 16; x < 256; ++x) {
			const size_t at = (static_cast<size_t>(z) * TerrainImpl::PAGE_TEXELS + x) * 4;
			for (u32 channel = 0; channel < 4; ++channel) {
				differing += cached.weights.values[at + channel] != expectedTexels.values[at + channel] ? 1u : 0u;
			}
		}
	}
	EXPECT_EQ(differing, 0u);
	EXPECT_EQ(page.flags & TerrainImpl::PAGE_FLAG_HOLES, 0u);

	const TerrainImpl::PageKey holed{2, 2, 1};
	ASSERT_TRUE(cache.Read(holed, page));
	EXPECT_NE(page.flags & TerrainImpl::PAGE_FLAG_HOLES, 0u);
	ASSERT_TRUE(cache.ReadTexels(holed, cached));
	const i32 inside = (1320 - 1024) / 2 + static_cast<i32>(TerrainImpl::PAGE_BORDER);
	const u8* texel = cached.weights.values.data() + (static_cast<size_t>(inside) * TerrainImpl::PAGE_TEXELS + inside) * 4;
	EXPECT_LT(texel[0] + texel[1] + texel[2] + texel[3], 128);

	const TerrainImpl::PageKey levelTwo{0, 0, 2};
	direct(levelTwo, expected, expectedTexels, expectedWide);
	ASSERT_TRUE(cache.ReadTexels(levelTwo, cached));
	i32 largest = 0;
	for (u32 z = 32; z < 240; ++z) {
		for (u32 x = 32; x < 240; ++x) {
			const size_t at = (static_cast<size_t>(z) * TerrainImpl::PAGE_TEXELS + x) * 4;
			for (u32 channel = 0; channel < 4; ++channel) {
				largest = std::max(largest, std::abs(static_cast<i32>(cached.weights.values[at + channel]) - static_cast<i32>(expectedTexels.values[at + channel])));
			}
		}
	}
	EXPECT_LE(largest, 2);
	std::filesystem::remove_all(built.folder);
}

TEST(TerrainFarCacheTest, EditRebuildsOnlyPagesReadingIt) {
	Built built = WriteTerrain("far_edit");
	TileReader reader(built.grid, built.files, 16);
	FarCache cache(reader, built.cache);
	ASSERT_TRUE(cache.Update());
	const u64 far = cache.GetInputKey(TerrainImpl::PageKey{0, 0, 1});
	TerrainImpl::PageData before;
	ASSERT_TRUE(cache.Read(TerrainImpl::PageKey{0, 0, 1}, before));

	Rewrite(built, 5, 5, true);
	TileReader fresh(built.grid, built.files, 16);
	FarCache updated(fresh, built.cache);
	ASSERT_TRUE(updated.Update());
	i32 first1 = 0;
	const i32 level1 = Readers(4, 6, SIDE / 2, first1);
	i32 first2 = 0;
	const i32 level2 = Readers(first1, first1 + level1 - 1, SIDE / 4, first2);
	EXPECT_EQ(level1, 3);
	EXPECT_EQ(level2, 2);
	EXPECT_EQ(updated.GetStats().tilesHashed, 1u);
	EXPECT_EQ(updated.GetStats().built, static_cast<u32>(level1 * level1 + level2 * level2));
	EXPECT_EQ(updated.GetInputKey(TerrainImpl::PageKey{0, 0, 1}), far);
	EXPECT_NE(updated.GetInputKey(TerrainImpl::PageKey{2, 2, 1}), 0u);
	TerrainImpl::PageData after;
	ASSERT_TRUE(updated.Read(TerrainImpl::PageKey{0, 0, 1}, after));
	EXPECT_TRUE(after.heights == before.heights);
	EXPECT_TRUE(after.normals == before.normals);
	std::filesystem::remove_all(built.folder);
}

TEST(TerrainFarCacheTest, ChangedTileIsFoundByItsStamp) {
	Built built = WriteTerrain("far_stamp");
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().tilesHashed, static_cast<u32>(SIDE * SIDE));
	}
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().tilesHashed, 0u);
		EXPECT_EQ(cache.GetStats().built, 0u);
	}
	Rewrite(built, 1, 6, false);
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().tilesHashed, 1u);
		EXPECT_EQ(cache.GetStats().built, 0u);
	}
	Rewrite(built, 1, 6, true);
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().tilesHashed, 1u);
		EXPECT_GT(cache.GetStats().built, 0u);
	}
	std::filesystem::remove_all(built.folder);
}

TEST(TerrainFarCacheTest, LanesBuildWhatOneBuilds) {
	Built built = WriteTerrain("far_lanes", true);
	Vector<u8> alone{GetMemoryResource(MemTag::Scene)};
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().lanes, 1u);
		EXPECT_EQ(cache.GetStats().tilesDerived, static_cast<u32>(SIDE * SIDE));
		const Buffer bytes = FileSystem::ReadFile(built.cache, MemTag::Scene);
		ASSERT_TRUE(bytes);
		alone.assign(bytes.data, bytes.data + bytes.size);
	}
	std::filesystem::remove(std::filesystem::path(built.cache.ToString()));
	const bool jobs = JobSystem::GetWorkerCount() == 0;
	if (jobs) {
		JobSystem::Initialize();
	}
	if (JobSystem::GetWorkerCount() < 3) {
		if (jobs) {
			JobSystem::Terminate();
		}
		GTEST_SKIP() << "fewer than 3 job workers";
	}
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_GT(cache.GetStats().lanes, 1u);
		EXPECT_EQ(cache.GetStats().tilesDerived, static_cast<u32>(SIDE * SIDE));
	}
	if (jobs) {
		JobSystem::Terminate();
	}
	const Buffer lanes = FileSystem::ReadFile(built.cache, MemTag::Scene);
	ASSERT_TRUE(lanes);
	ASSERT_EQ(lanes.size, alone.size());
	EXPECT_EQ(std::memcmp(lanes.data, alone.data(), alone.size()), 0);
	std::filesystem::remove_all(built.folder);
}

TEST(TerrainFarCacheTest, WrongKeyIsNeverUsed) {
	Built built = WriteTerrain("far_key");
	TerrainImpl::PageData good;
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		ASSERT_TRUE(cache.Read(TerrainImpl::PageKey{0, 0, 1}, good));
	}
	const std::filesystem::path file = built.folder / "terrain.slterrainfar";
	{
		std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
		ASSERT_TRUE(stream.good());
		u64 directory = 0;
		stream.seekg(32);
		stream.read(reinterpret_cast<char*>(&directory), sizeof(directory));
		u64 wrong = 0x1234;
		stream.seekp(static_cast<std::streamoff>(directory + 16));
		stream.write(reinterpret_cast<const char*>(&wrong), sizeof(wrong));
		u16 scribble[64];
		std::fill(std::begin(scribble), std::end(scribble), u16{7});
		stream.seekp(64);
		stream.write(reinterpret_cast<const char*>(scribble), sizeof(scribble));
	}
	{
		TileReader reader(built.grid, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().built, 1u);
		TerrainImpl::PageData page;
		ASSERT_TRUE(cache.Read(TerrainImpl::PageKey{0, 0, 1}, page));
		EXPECT_TRUE(page.heights == good.heights);
	}
	TerrainImpl::TerrainGrid other = built.grid;
	other.heightStep *= 2.0f;
	{
		TileReader reader(other, built.files, 16);
		FarCache cache(reader, built.cache);
		ASSERT_TRUE(cache.Update());
		EXPECT_EQ(cache.GetStats().built, 20u);
	}
	std::filesystem::remove_all(built.folder);
}
