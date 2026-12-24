#include "TestsPCH.h"

#include "TerrainFixtures.h"

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::TerrainTools;

namespace {

	constexpr u32 SMALL_SIDE = 257;
	constexpr size_t SMALL_SAMPLES = static_cast<size_t>(SMALL_SIDE) * SMALL_SIDE;
	constexpr size_t FIRST_CHUNK_BODY = TILE_HEADER_BYTES + 16;

	std::filesystem::path MakeScratchFolder(const char* name) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		std::filesystem::path root = std::filesystem::temp_directory_path() /
									 (str("shalltear_") + name + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		std::filesystem::create_directories(root);
		return root;
	}

	u32 ReadU32(const Vector<u8>& bytes, size_t at) {
		return static_cast<u32>(bytes[at]) | (static_cast<u32>(bytes[at + 1]) << 8) | (static_cast<u32>(bytes[at + 2]) << 16) |
			   (static_cast<u32>(bytes[at + 3]) << 24);
	}

	void WriteU32(Vector<u8>& bytes, size_t at, u32 value) {
		for (u32 shift = 0; shift < 4; ++shift) {
			bytes[at + shift] = static_cast<u8>(value >> (shift * 8));
		}
	}

	size_t FindChunk(const Vector<u8>& bytes, const char* tag, u32& outSize) {
		size_t at = TILE_HEADER_BYTES;
		const u32 count = ReadU32(bytes, 20);
		for (u32 chunk = 0; chunk < count; ++chunk) {
			const u32 size = ReadU32(bytes, at + 8);
			if (std::memcmp(bytes.data() + at, tag, 4) == 0) {
				outSize = size;
				return at + 16;
			}
			at += 16 + ((static_cast<size_t>(size) + 3) & ~size_t{3});
		}
		return 0;
	}

} // anonymous namespace

TEST(TerrainTileFileTest, HeightsRoundTrip) {
	TileData tile;
	TerrainTest::FillModelTile(tile, TerrainTest::ModelGrid(1), -3, 2);

	Vector<u8> bytes;
	EncodeTile(tile, bytes);

	TileHeader header;
	ASSERT_TRUE(DecodeTileHeader(bytes, header));
	EXPECT_EQ(header.version, TILE_FILE_VERSION);
	EXPECT_EQ(header.tilePages, 1u);
	EXPECT_EQ(header.x, -3);
	EXPECT_EQ(header.z, 2);
	EXPECT_EQ(header.chunkCount, 1u);

	TileData decoded;
	str error;
	ASSERT_TRUE(DecodeTile(bytes, decoded, error)) << error;
	EXPECT_EQ(decoded.x, -3);
	EXPECT_EQ(decoded.z, 2);
	ASSERT_EQ(decoded.heights.size(), SMALL_SAMPLES);
	EXPECT_TRUE(decoded.heights == tile.heights);
	EXPECT_GT(*std::max_element(tile.heights.begin(), tile.heights.end()), *std::min_element(tile.heights.begin(), tile.heights.end()));

	TileData large;
	TerrainTest::FillModelTile(large, TerrainTest::ModelGrid(4), 0, 0);
	EncodeTile(large, bytes);
	ASSERT_TRUE(DecodeTile(bytes, decoded, error)) << error;
	EXPECT_EQ(decoded.GetSide(), 1025u);
	EXPECT_TRUE(decoded.heights == large.heights);
}

TEST(TerrainTileFileTest, LowBytesComeBeforeHighBytes) {
	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 0);
	tile.heights[0] = 0x1234;
	tile.heights[1] = 0x1235;

	Vector<u8> bytes;
	EncodeTile(tile, bytes);
	ASSERT_EQ(std::memcmp(bytes.data(), "SLTT", 4), 0);
	ASSERT_EQ(std::memcmp(bytes.data() + TILE_HEADER_BYTES, "HGHT", 4), 0);
	ASSERT_EQ(ReadU32(bytes, TILE_HEADER_BYTES + 8), SMALL_SAMPLES * 2);

	const u8* low = bytes.data() + FIRST_CHUNK_BODY;
	const u8* high = low + SMALL_SAMPLES;
	EXPECT_EQ(low[0], 0x68);
	EXPECT_EQ(high[0], 0x24);
	EXPECT_EQ(low[1], 0x02);
	EXPECT_EQ(high[1], 0x00);
	EXPECT_EQ(low[2], 0x69);
	EXPECT_EQ(high[2], 0x24);
	EXPECT_EQ(low[SMALL_SIDE], 0x67);
	EXPECT_EQ(high[SMALL_SIDE], 0x24);
	EXPECT_EQ(low[SMALL_SIDE + 1], 0x01);
	EXPECT_EQ(low[SMALL_SIDE + 2], 0x6A);
	EXPECT_EQ(high[SMALL_SIDE + 2], 0x24);
	EXPECT_EQ(low[SMALL_SIDE + 3], 0x00);

	EXPECT_EQ(ReadU32(bytes, TILE_HEADER_BYTES + 12), PakCrc32c(low, SMALL_SAMPLES * 2));
}

TEST(TerrainTileFileTest, PlaneBlocksAreAbsentConstantOrRaw) {
	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 100);
	TileLayerWeights plane;
	plane.layer = 7;
	plane.weights.assign(SMALL_SAMPLES, 0);
	for (u32 z = 0; z < TILE_PLANE_BLOCK; ++z) {
		for (u32 x = 0; x < TILE_PLANE_BLOCK; ++x) {
			plane.weights[static_cast<size_t>(z) * SMALL_SIDE + TILE_PLANE_BLOCK + x] = 200;
			plane.weights[static_cast<size_t>(z) * SMALL_SIDE + TILE_PLANE_BLOCK * 2 + x] = static_cast<u8>(x + z);
		}
		plane.weights[static_cast<size_t>(z) * SMALL_SIDE + SMALL_SIDE - 1] = 9;
	}
	tile.weights.push_back(plane);
	tile.holes.assign(SMALL_SAMPLES, 0);
	tile.holes[SMALL_SAMPLES - 1] = 255;

	Vector<u8> bytes;
	EncodeTile(tile, bytes);

	u32 size = 0;
	const size_t body = FindChunk(bytes, "WGHT", size);
	ASSERT_NE(body, 0u);
	constexpr u32 BLOCKS = 9;
	EXPECT_EQ(size, BLOCKS * BLOCKS + 2 + TILE_PLANE_BLOCK * TILE_PLANE_BLOCK);
	EXPECT_EQ(bytes[body + 0], 0);
	EXPECT_EQ(bytes[body + 1], 1);
	EXPECT_EQ(bytes[body + 2], 2);
	EXPECT_EQ(bytes[body + 3], 0);
	EXPECT_EQ(bytes[body + 8], 1);
	EXPECT_EQ(bytes[body + BLOCKS * BLOCKS], 200);
	EXPECT_EQ(bytes[body + BLOCKS * BLOCKS + 1], 9);
	EXPECT_EQ(bytes[body + BLOCKS * BLOCKS + 2 + TILE_PLANE_BLOCK + 3], 4);

	const size_t holes = FindChunk(bytes, "HOLE", size);
	ASSERT_NE(holes, 0u);
	EXPECT_EQ(size, BLOCKS * BLOCKS + 1);
	EXPECT_EQ(bytes[holes + BLOCKS * BLOCKS - 1], 1);

	TileData decoded;
	str error;
	ASSERT_TRUE(DecodeTile(bytes, decoded, error)) << error;
	ASSERT_EQ(decoded.weights.size(), 1u);
	EXPECT_EQ(decoded.weights[0].layer, 7);
	EXPECT_TRUE(decoded.weights[0].weights == plane.weights);
	EXPECT_TRUE(decoded.holes == tile.holes);
}

TEST(TerrainTileFileTest, UnknownChunkIsKept) {
	TileData tile;
	MakeFlatTile(tile, 1, 4, -4, 321);
	Vector<u8> bytes;
	EncodeTile(tile, bytes);

	const u8 payload[5] = {1, 2, 3, 4, 5};
	const u8 tail[] = {'X', 'T', 'R', 'A', 3, 0, 9, 0, 5, 0, 0, 0};
	bytes.insert(bytes.end(), tail, tail + sizeof(tail));
	bytes.resize(bytes.size() + 4);
	WriteU32(bytes, bytes.size() - 4, PakCrc32c(payload, sizeof(payload)));
	bytes.insert(bytes.end(), payload, payload + sizeof(payload));
	bytes.resize(bytes.size() + 3, 0);
	WriteU32(bytes, 20, 2);

	TileData decoded;
	str error;
	ASSERT_TRUE(DecodeTile(bytes, decoded, error)) << error;
	ASSERT_EQ(decoded.unknown.size(), 1u);
	EXPECT_EQ(std::memcmp(decoded.unknown[0].tag.data(), "XTRA", 4), 0);
	EXPECT_EQ(decoded.unknown[0].version, 3);
	EXPECT_EQ(decoded.unknown[0].index, 9);
	ASSERT_EQ(decoded.unknown[0].bytes.size(), sizeof(payload));
	EXPECT_EQ(std::memcmp(decoded.unknown[0].bytes.data(), payload, sizeof(payload)), 0);
	EXPECT_TRUE(decoded.heights == tile.heights);

	Vector<u8> written;
	EncodeTile(decoded, written);
	EXPECT_TRUE(written == bytes);

	bytes[bytes.size() - 4] ^= 0xFF;
	EXPECT_FALSE(DecodeTile(bytes, decoded, error));
	EXPECT_NE(error.find("XTRA"), str::npos);
}

TEST(TerrainTileFileTest, TreesRoundTrip) {
	TileData tile;
	MakeFlatTile(tile, 1, 2, -3, 321);
	TileTree first;
	first.kind = 3;
	first.x = 100;
	first.z = 65000;
	first.angle = 200;
	first.width = 90;
	first.height = 160;
	first.tint[0] = 10;
	first.tint[1] = 20;
	first.tint[2] = 30;
	TileTree second;
	second.kind = 513;
	second.x = 65535;
	tile.trees = {first, second};
	Vector<u8> bytes;
	EncodeTile(tile, bytes);
	u32 size = 0;
	const size_t body = FindChunk(bytes, "TREE", size);
	ASSERT_NE(body, 0u);
	ASSERT_EQ(size, 2u * TILE_TREE_BYTES);
	EXPECT_EQ(bytes[body], 3);
	EXPECT_EQ(bytes[body + 12], 1);
	EXPECT_EQ(bytes[body + 13], 2);

	TileData decoded;
	str error;
	ASSERT_TRUE(DecodeTile(bytes, decoded, error)) << error;
	ASSERT_EQ(decoded.trees.size(), 2u);
	EXPECT_EQ(decoded.trees[0].kind, 3);
	EXPECT_EQ(decoded.trees[0].x, 100);
	EXPECT_EQ(decoded.trees[0].z, 65000);
	EXPECT_EQ(decoded.trees[0].angle, 200);
	EXPECT_EQ(decoded.trees[0].width, 90);
	EXPECT_EQ(decoded.trees[0].height, 160);
	EXPECT_EQ(decoded.trees[0].tint[0], 10);
	EXPECT_EQ(decoded.trees[0].tint[1], 20);
	EXPECT_EQ(decoded.trees[0].tint[2], 30);
	EXPECT_EQ(decoded.trees[1].kind, 513);
	EXPECT_EQ(decoded.trees[1].x, 65535);
	EXPECT_EQ(decoded.trees[1].width, 128);

	tile.trees.clear();
	EncodeTile(tile, bytes);
	EXPECT_EQ(FindChunk(bytes, "TREE", size), 0u);
}

TEST(TerrainTileFileTest, BrokenTreeChunkIsRefused) {
	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 321);
	tile.trees.resize(2);
	Vector<u8> bytes;
	EncodeTile(tile, bytes);
	u32 size = 0;
	const size_t body = FindChunk(bytes, "TREE", size);
	ASSERT_NE(body, 0u);
	WriteU32(bytes, body - 8, size - 1);
	TileData decoded;
	str error;
	EXPECT_FALSE(DecodeTile(bytes, decoded, error));
	EXPECT_FALSE(error.empty());
}

TEST(TerrainTileFileTest, ClearingAKindKeepsTheOthers) {
	const std::filesystem::path root = MakeScratchFolder("tile_trees_clear");
	const Path path((root / "tile.slterraintile").generic_string());
	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 321);
	tile.trees.resize(3);
	tile.trees[1].kind = 2;
	str error;
	ASSERT_TRUE(SaveTile(path, tile, error)) << error;
	ASSERT_TRUE(ClearTileFileTrees(path, 2, error)) << error;
	TileData loaded;
	ASSERT_TRUE(LoadTile(path, loaded, error)) << error;
	ASSERT_EQ(loaded.trees.size(), 2u);
	EXPECT_EQ(loaded.trees[0].kind, 0);
	EXPECT_EQ(loaded.trees[1].kind, 0);
	ASSERT_TRUE(ClearTileFileTrees(path, 5, error)) << error;
	ASSERT_TRUE(LoadTile(path, loaded, error)) << error;
	EXPECT_EQ(loaded.trees.size(), 2u);
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
}

TEST(TerrainTileFileTest, WritesThroughATemporaryFile) {
	const std::filesystem::path root = MakeScratchFolder("terrain_tile");
	const std::filesystem::path file = root / "x0_z0.slterraintile";
	const Path path(file.generic_string());

	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 500);
	str error;
	ASSERT_TRUE(SaveTile(path, tile, error)) << error;
	EXPECT_TRUE(std::filesystem::exists(file));
	EXPECT_FALSE(std::filesystem::exists(root / "x0_z0.slterraintile.tmp"));

	tile.heights[77] = 501;
	ASSERT_TRUE(SaveTile(path, tile, error)) << error;
	EXPECT_FALSE(std::filesystem::exists(root / "x0_z0.slterraintile.tmp"));

	TileHeader header;
	ASSERT_TRUE(LoadTileHeader(path, header));
	EXPECT_EQ(header.tilePages, 1u);
	TileData loaded;
	ASSERT_TRUE(LoadTile(path, loaded, error)) << error;
	EXPECT_EQ(loaded.heights[77], 501);
	EXPECT_EQ(loaded.heights[78], 500);

	const std::filesystem::path taken = root / "taken.slterraintile";
	std::filesystem::create_directories(taken / "inside");
	EXPECT_FALSE(SaveTile(Path(taken.generic_string()), tile, error));
	EXPECT_FALSE(error.empty());
	EXPECT_TRUE(std::filesystem::is_directory(taken / "inside"));
	EXPECT_FALSE(std::filesystem::exists(root / "taken.slterraintile.tmp"));

	std::error_code ec;
	std::filesystem::remove_all(root, ec);
}

TEST(TerrainTileFileTest, SaveWaitsForAReader) {
	const std::filesystem::path root = MakeScratchFolder("terrain_tile_reader");
	const std::filesystem::path file = root / "x0_z0.slterraintile";
	const Path path(file.generic_string());
	TileData tile;
	MakeFlatTile(tile, 1, 0, 0, 500);
	str error;
	ASSERT_TRUE(SaveTile(path, tile, error)) << error;
	tile.heights[77] = 501;
	bool saved = false;
	{
		std::ifstream held(file, std::ios::binary);
		ASSERT_TRUE(held.is_open());
		std::thread writer([&]() { saved = SaveTile(path, tile, error); });
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		held.close();
		writer.join();
	}
	EXPECT_TRUE(saved) << error;
	TileData loaded;
	ASSERT_TRUE(LoadTile(path, loaded, error)) << error;
	EXPECT_EQ(loaded.heights[77], 501);
	EXPECT_FALSE(std::filesystem::exists(root / "x0_z0.slterraintile.tmp"));
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
}

TEST(TerrainTileFileTest, DisagreeingEdgeTakesTheLowerTile) {
	TileData lower;
	TileData upper;
	MakeFlatTile(lower, 1, 0, 0, 100);
	MakeFlatTile(upper, 1, 1, 0, 100);
	for (u32 z = 0; z < SMALL_SIDE; ++z) {
		lower.heights[static_cast<size_t>(z) * SMALL_SIDE + SMALL_SIDE - 1] = static_cast<u16>(200 + z);
		upper.heights[static_cast<size_t>(z) * SMALL_SIDE] = static_cast<u16>(300 + z);
	}
	TileLayerWeights grass;
	grass.layer = 2;
	grass.weights.assign(SMALL_SAMPLES, 255);
	lower.weights.push_back(grass);
	TileLayerWeights rock;
	rock.layer = 5;
	rock.weights.assign(SMALL_SAMPLES, 255);
	upper.weights.push_back(rock);
	lower.holes.assign(SMALL_SAMPLES, 0);
	lower.holes[SMALL_SIDE - 1] = 255;

	EXPECT_TRUE(ReconcileSharedEdge(lower, upper, true));
	for (u32 z = 0; z < SMALL_SIDE; ++z) {
		EXPECT_EQ(upper.heights[static_cast<size_t>(z) * SMALL_SIDE], 200 + z);
		EXPECT_EQ(upper.heights[static_cast<size_t>(z) * SMALL_SIDE + 1], 100);
	}
	EXPECT_EQ(lower.heights[SMALL_SIDE - 1], 200);
	ASSERT_EQ(upper.weights.size(), 2u);
	EXPECT_EQ(upper.weights[0].layer, 2);
	EXPECT_EQ(upper.weights[0].weights[0], 255);
	EXPECT_EQ(upper.weights[0].weights[1], 0);
	EXPECT_EQ(upper.weights[1].layer, 5);
	EXPECT_EQ(upper.weights[1].weights[0], 0);
	EXPECT_EQ(upper.weights[1].weights[1], 255);
	ASSERT_EQ(upper.holes.size(), SMALL_SAMPLES);
	EXPECT_EQ(upper.holes[0], 255);
	EXPECT_EQ(upper.holes[SMALL_SIDE], 0);

	EXPECT_FALSE(ReconcileSharedEdge(lower, upper, true));

	TileData below;
	MakeFlatTile(below, 1, 0, 1, 100);
	EXPECT_TRUE(ReconcileSharedEdge(lower, below, false));
	EXPECT_EQ(below.heights[SMALL_SIDE - 1], lower.heights[SMALL_SAMPLES - 1]);
	EXPECT_EQ(below.heights[0], 100);
}

TEST(TerrainTileFileTest, FixtureTilesShareTheirEdges) {
	const std::filesystem::path root = MakeScratchFolder("terrain_tiles");
	const TerrainImpl::TerrainGrid grid = TerrainTest::ModelGrid(1);
	str error;
	ASSERT_TRUE(TerrainTest::WriteModelTiles(root, grid, 1, error)) << error;

	TileData tiles[2][2];
	for (i32 z = -1; z < 1; ++z) {
		for (i32 x = -1; x < 1; ++x) {
			ASSERT_TRUE(LoadTile(Path((root / TerrainTest::TileFileName(x, z)).generic_string()), tiles[z + 1][x + 1], error)) << error;
			EXPECT_EQ(tiles[z + 1][x + 1].x, x);
			EXPECT_EQ(tiles[z + 1][x + 1].z, z);
		}
	}
	EXPECT_EQ(tiles[1][1].heights[0], TerrainTest::ModelSample(grid, 0, 0));
	EXPECT_EQ(tiles[0][0].heights[5 * SMALL_SIDE + 3], TerrainTest::ModelSample(grid, -256 + 3, -256 + 5));
	EXPECT_FALSE(ReconcileSharedEdge(tiles[0][0], tiles[0][1], true));
	EXPECT_FALSE(ReconcileSharedEdge(tiles[0][0], tiles[1][0], false));
	EXPECT_FALSE(ReconcileSharedEdge(tiles[0][1], tiles[1][1], false));
	EXPECT_FALSE(ReconcileSharedEdge(tiles[1][0], tiles[1][1], true));

	std::error_code ec;
	std::filesystem::remove_all(root, ec);
}
