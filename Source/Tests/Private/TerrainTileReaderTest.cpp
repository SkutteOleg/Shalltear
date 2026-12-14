#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TerrainFixtures.h"

#include "Sources/TileReader.h"

#include <algorithm>
#include <filesystem>

using namespace Shalltear;
using namespace Shalltear::TerrainTools;
using namespace TerrainTest;

TEST(TerrainTileReaderTest, SharedSamplesComeFromTheFirstTile) {
	DeviceLossTest::ScopedLog log;
	const std::filesystem::path folder = MakeTerrainScratch("tile_reader_shared");
	const TerrainImpl::TerrainGrid grid = ModelGrid(1);
	Vector<TileFile> files = WriteTileFiles(folder, grid, 0, 0, 2, 2);
	ASSERT_EQ(files.size(), 4u);
	files.erase(std::remove_if(files.begin(), files.end(), [](const TileFile& file) { return file.x == 0 && file.z == 1; }), files.end());
	std::filesystem::remove(folder / TileFileName(0, 1));

	const u32 side = TerrainImpl::TileSamples(grid.tilePages);
	const i32 cells = static_cast<i32>(side - 1);
	TileData tile;
	str error;
	FillModelTile(tile, grid, 1, 0);
	for (u32 row = 0; row < side; ++row) {
		tile.heights[static_cast<size_t>(row) * side] = static_cast<u16>(tile.heights[static_cast<size_t>(row) * side] + 100);
	}
	ASSERT_TRUE(SaveTile(Path((folder / TileFileName(1, 0)).generic_string()), tile, error)) << error;
	FillModelTile(tile, grid, 1, 1);
	for (u32 column = 0; column < side; ++column) {
		tile.heights[column] = static_cast<u16>(tile.heights[column] + 50);
	}
	ASSERT_TRUE(SaveTile(Path((folder / TileFileName(1, 1)).generic_string()), tile, error)) << error;

	TileReader reader(grid, files, 4);
	const std::shared_ptr<const DecodedTile> right = reader.Get(1, 0, error);
	ASSERT_NE(right, nullptr) << error;
	for (u32 row = 0; row < side; ++row) {
		ASSERT_EQ(right->heights[static_cast<size_t>(row) * side], ModelSample(grid, cells, row)) << "row " << row;
	}
	Grid<u16> heights;
	ASSERT_TRUE(reader.ReadHeights(SampleRect{cells - 2, 0, cells + 2, cells * 2}, heights, error)) << error;
	for (i32 z = 0; z <= cells * 2; ++z) {
		ASSERT_EQ(*heights.At(cells, z), ModelSample(grid, cells, z)) << "z " << z;
	}
	for (i32 x = cells - 2; x <= cells + 2; ++x) {
		ASSERT_EQ(*heights.At(x, cells), ModelSample(grid, x, cells)) << "x " << x;
	}
	ASSERT_TRUE(reader.ReadHeights(SampleRect{cells, cells - 2, cells * 2, cells + 2}, heights, error)) << error;
	EXPECT_EQ(log.Delivered().Count("don't agree on their shared samples"), 3u);
	std::filesystem::remove_all(folder);
}
