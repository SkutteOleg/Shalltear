#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include <atomic>
#include <chrono>
#include <filesystem>

using namespace Shalltear;

namespace {

	class TerrainAssetTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_terrain_asset_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			TypeRegistry::InitializePrimitives();
		}

		void TearDown() override {
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Path File(const char* name) const { return Path((_root / name).generic_string()); }
	};

} // anonymous namespace

TEST_F(TerrainAssetTest, DocumentRoundTrip) {
	TerrainAsset* asset = New<TerrainAsset>(MemTag::Asset);
	asset->spacing = 0.5f;
	asset->heightBase = -64.0f;
	asset->heightStep = 1.0f / 256.0f;
	asset->tilePages = 2;
	ASSERT_TRUE(asset->SetTile(0, 0, Guid{0x11, 0x22}));
	ASSERT_TRUE(asset->SetTile(-1, 0, Guid{0x33, 0x44}));
	ASSERT_TRUE(asset->SetTile(0, -2, Guid{0x55, 0x66}));
	EXPECT_FALSE(asset->SetTile(5, 5, Guid{}));
	ASSERT_TRUE(asset->Export(File("World.slterrain")));

	TerrainAsset* loaded = New<TerrainAsset>(MemTag::Asset);
	ASSERT_TRUE(loaded->Import(File("World.slterrain")));
	EXPECT_FLOAT_EQ(loaded->spacing, 0.5f);
	EXPECT_FLOAT_EQ(loaded->heightBase, -64.0f);
	EXPECT_FLOAT_EQ(loaded->heightStep, 1.0f / 256.0f);
	EXPECT_EQ(loaded->tilePages, 2u);
	ASSERT_EQ(loaded->GetTileCount(), 3u);

	Guid tile;
	EXPECT_TRUE(loaded->FindTile(-1, 0, tile));
	EXPECT_EQ(tile, (Guid{0x33, 0x44}));
	EXPECT_TRUE(loaded->FindTile(0, -2, tile));
	EXPECT_EQ(tile, (Guid{0x55, 0x66}));
	EXPECT_FALSE(loaded->FindTile(1, 0, tile));

	EXPECT_TRUE(loaded->SetTile(0, 0, Guid{0x77, 0x88}));
	EXPECT_EQ(loaded->GetTileCount(), 3u);
	EXPECT_TRUE(loaded->FindTile(0, 0, tile));
	EXPECT_EQ(tile, (Guid{0x77, 0x88}));
	EXPECT_TRUE(loaded->RemoveTile(-1, 0));
	EXPECT_FALSE(loaded->RemoveTile(-1, 0));
	EXPECT_EQ(loaded->GetTileCount(), 2u);

	Delete(loaded);
	Delete(asset);
}

TEST_F(TerrainAssetTest, TileListIsSortedOnSave) {
	TerrainAsset* asset = New<TerrainAsset>(MemTag::Asset);
	const i32 places[6][2] = {{2, 1}, {-3, 1}, {0, -1}, {1, -1}, {-1, 0}, {0, 0}};
	for (u32 index = 0; index < 6; ++index) {
		ASSERT_TRUE(asset->SetTile(places[index][0], places[index][1], Guid{index + 1, 9}));
	}
	const i32 sorted[6][2] = {{0, -1}, {1, -1}, {-1, 0}, {0, 0}, {-3, 1}, {2, 1}};
	for (u32 index = 0; index < 6; ++index) {
		TerrainTileRef entry;
		ASSERT_TRUE(asset->GetTile(index, entry));
		EXPECT_EQ(entry.x, sorted[index][0]);
		EXPECT_EQ(entry.z, sorted[index][1]);
	}
	ASSERT_TRUE(asset->Export(File("Sorted.slterrain")));
	const str text = FileSystem::ReadTextFile(File("Sorted.slterrain"));
	EXPECT_LT(text.find("\"0 -1 "), text.find("\"1 -1 "));
	EXPECT_LT(text.find("\"1 -1 "), text.find("\"-1 0 "));
	EXPECT_LT(text.find("\"-3 1 "), text.find("\"2 1 "));
	EXPECT_NE(text.find("\"2 1 0000000000000001-0000000000000009\""), str::npos);

	std::swap(asset->tiles[0], asset->tiles[5]);
	asset->tiles.push_back("7 7 not-a-guid");
	asset->tiles.push_back("1 -1 00000000000000aa-00000000000000bb");
	asset->tiles.push_back("nine 0 0000000000000001-0000000000000009");
	ASSERT_TRUE(asset->Export(File("Mixed.slterrain")));

	TerrainAsset* loaded = New<TerrainAsset>(MemTag::Asset);
	ASSERT_TRUE(loaded->Import(File("Mixed.slterrain")));
	ASSERT_EQ(loaded->GetTileCount(), 6u);
	for (u32 index = 0; index < 6; ++index) {
		TerrainTileRef entry;
		ASSERT_TRUE(loaded->GetTile(index, entry));
		EXPECT_EQ(entry.x, sorted[index][0]);
		EXPECT_EQ(entry.z, sorted[index][1]);
	}
	Guid tile;
	ASSERT_TRUE(loaded->FindTile(1, -1, tile));
	EXPECT_EQ(tile, (Guid{4, 9}));

	asset->tilePages = 3;
	ASSERT_TRUE(asset->Export(File("Bad.slterrain")));
	EXPECT_FALSE(loaded->Import(File("Bad.slterrain")));
	asset->tilePages = 4;
	asset->heightStep = 0.3f;
	ASSERT_TRUE(asset->Export(File("Bad.slterrain")));
	EXPECT_FALSE(loaded->Import(File("Bad.slterrain")));

	Delete(loaded);
	Delete(asset);
}

#endif
