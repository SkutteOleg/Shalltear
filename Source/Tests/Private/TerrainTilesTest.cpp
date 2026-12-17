#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr u32 SIDE = 1025;

	class TerrainTilesTest : public TerrainTilesFixture {
	protected:
		void WriteRaw(std::string_view name, u32 side, u16 value) const {
			Vector<u8> bytes(static_cast<size_t>(side) * side * 2, u8{0}, GetMemoryResource(MemTag::Editor));
			for (size_t at = 0; at < bytes.size(); at += 2) {
				bytes[at] = static_cast<u8>(value);
				bytes[at + 1] = static_cast<u8>(value >> 8);
			}
			std::ofstream out(Physical(name), std::ios::binary);
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
	};

} // anonymous namespace

TEST_F(TerrainTilesTest, ClickAddsANeighbor) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> ground = MakeEditableGround();
	ASSERT_TRUE(ground.IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	const u32 depth = UndoSystem::GetUndoDepth();
	EXPECT_NE(StatusAt(1536.0f, 512.0f).find("add the tile 1, 0"), str::npos) << StatusAt(1536.0f, 512.0f);
	EXPECT_NE(StatusAt(3584.0f, 512.0f).find("next to a tile"), str::npos) << StatusAt(3584.0f, 512.0f);
	EXPECT_FALSE(PressAt(3584.0f, 512.0f));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Add Tile");
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(FileTile(1, 0).GetSide(), SIDE);
	EXPECT_EQ(TileList().size(), 2u);
	EXPECT_NE(StatusAt(1536.0f, 512.0f).find("Tile 1, 0"), str::npos);
	AssetDatabase::CollectGarbage();
	EXPECT_TRUE(GroundHasItsAsset(ground));
	ASSERT_TRUE(SceneViewTools::SetMode(1));
	EXPECT_TRUE(GroundAt(1536.0f, 512.0f));
}

TEST_F(TerrainTilesTest, NewTileContinuesItsNeighborsEdge) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(1016.0f, 512.0f, 0.3));
	const Vector<u16> raised = HotHeights(0, 0);
	ASSERT_EQ(raised.size(), static_cast<size_t>(SIDE) * SIDE);
	const u16 flat = raised[0];
	ASSERT_GT(raised[512 * SIDE + 1024], flat);
	ASSERT_TRUE(SetTerrainSetting<bool>("tilesFillFromNeighbors", true));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	const TerrainTools::TileData made = FileTile(1, 0);
	ASSERT_EQ(made.heights.size(), raised.size());
	for (u32 row = 0; row < SIDE; ++row) {
		ASSERT_EQ(made.heights[row * SIDE], raised[row * SIDE + 1024]) << row;
	}
	EXPECT_EQ(made.heights[512 * SIDE + 600], raised[512 * SIDE + 1024]);
	EXPECT_EQ(made.heights[10 * SIDE + 600], flat);

	ASSERT_TRUE(SetTerrainSetting<bool>("tilesFillFromNeighbors", false));
	ASSERT_TRUE(PressAt(512.0f, 1536.0f));
	const TerrainTools::TileData plain = FileTile(0, 1);
	ASSERT_EQ(plain.heights.size(), raised.size());
	for (u32 column = 0; column < SIDE; ++column) {
		ASSERT_EQ(plain.heights[column], raised[1024 * SIDE + column]) << column;
	}
	EXPECT_EQ(plain.heights[512 * SIDE + 512], flat);
}

TEST_F(TerrainTilesTest, RemoveAsksAndUndoes) {
	ASSERT_TRUE(Loaded());
	const Handle<SceneObject> ground = MakeEditableGround();
	ASSERT_TRUE(ground.IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ToolRig rig;
	ASSERT_TRUE(rig.Build());
	EXPECT_TRUE(PressAt(512.0f, 512.0f, true));
	EXPECT_NE(SceneViewTools::GetStatus().find("can't be removed"), std::string_view::npos) << SceneViewTools::GetStatus();
	EXPECT_FALSE(rig.context.IsAlive(UITest::FindByText(rig.context, rig.context.GetRoot(), "Remove")));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	ASSERT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	const u32 depth = UndoSystem::GetUndoDepth();
	EXPECT_TRUE(PressAt(1536.0f, 512.0f, true));
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	ASSERT_TRUE(rig.Click("Remove"));
	EditorFrames(1);
	EXPECT_FALSE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 1u);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Remove Tile");
	UndoSystem::Undo();
	EditorFrames(1);
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 2u);
	UndoSystem::Redo();
	EditorFrames(1);
	EXPECT_FALSE(std::filesystem::exists(TilePath(1, 0)));
	UndoSystem::Undo();
	UndoSystem::Undo();
	EditorFrames(1);
	EXPECT_FALSE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 1u);
	AssetDatabase::CollectGarbage();
	EXPECT_TRUE(GroundHasItsAsset(ground));
}

TEST_F(TerrainTilesTest, RemoveWaitsForAReader) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ToolRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f, true));
	std::ifstream held(TilePath(1, 0), std::ios::binary);
	ASSERT_TRUE(held.is_open());
	std::thread release([&held]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		held.close();
	});
	const bool removed = rig.Click("Remove");
	release.join();
	ASSERT_TRUE(removed);
	EditorFrames(1);
	EXPECT_FALSE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 1u);
	UndoSystem::Undo();
	EditorFrames(1);
	EXPECT_TRUE(std::filesystem::exists(TilePath(1, 0)));
	EXPECT_EQ(TileList().size(), 2u);
}

TEST_F(TerrainTilesTest, TerrainAssetListFollows) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	ASSERT_TRUE(PressAt(-512.0f, 512.0f));
	const Vector<str> listed = TileList();
	ASSERT_EQ(listed.size(), 3u);
	const auto lists = [](const Vector<str>& tiles, i32 x, i32 z, const Guid& guid) {
		return std::find(tiles.begin(), tiles.end(), std::format("{} {} {}", x, z, guid.ToString())) != tiles.end();
	};
	const Guid right = AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.tiles/x1_z0.slterraintile"));
	const Guid left = AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.tiles/x-1_z0.slterraintile"));
	ASSERT_TRUE(right.IsValid());
	ASSERT_TRUE(left.IsValid());
	EXPECT_TRUE(lists(listed, 1, 0, right));
	EXPECT_TRUE(lists(listed, -1, 0, left));
	UndoSystem::Undo();
	EditorFrames(1);
	EXPECT_EQ(TileList().size(), 2u);
	EXPECT_FALSE(lists(TileList(), -1, 0, left));
	UndoSystem::Redo();
	EditorFrames(1);
	EXPECT_TRUE(lists(TileList(), -1, 0, left));
	EXPECT_EQ(AssetDatabase::LookupGuid(Path("project://Assets/New Terrain.tiles/x-1_z0.slterraintile")), left);
	ASSERT_TRUE(SceneViewTools::SetMode(1));
	EXPECT_TRUE(GroundAt(-512.0f, 512.0f));
}

TEST_F(TerrainTilesTest, SharedEdgeIsWrittenToBoth) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", TILES_MODE));
	ASSERT_TRUE(SetTerrainSetting<bool>("tilesFillFromNeighbors", false));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	constexpr u16 Value = 40000;
	WriteRaw("Heights.raw", SIDE, Value);
	TilesRig tiles;
	ASSERT_NE(tiles.Title().find("2 tile(s)"), str::npos) << tiles.Title();
	tiles.RightClickCell(1, 0);
	ASSERT_TRUE(tiles.Click("Import Heights..."));
	const UI::ElementHandle file = tiles.FieldAfter("File");
	ASSERT_TRUE(tiles.context.IsAlive(file));
	tiles.context.SetTextString(file, Physical("Heights.raw").generic_string());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(tiles.Click("Import"));
	EXPECT_TRUE(tiles.context.IsAlive(UITest::FindByTextContaining(tiles.context, tiles.context.GetRoot(), "1 tile(s), 1,025 by 1,025 samples, 0 clamped")));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Import Heights");
	const Vector<u16> left = HotHeights(0, 0);
	const Vector<u16> right = HotHeights(1, 0);
	ASSERT_EQ(left.size(), static_cast<size_t>(SIDE) * SIDE);
	ASSERT_EQ(right.size(), left.size());
	for (u32 row = 0; row < SIDE; ++row) {
		ASSERT_EQ(left[row * SIDE + 1024], Value) << row;
		ASSERT_EQ(right[row * SIDE], Value) << row;
	}
	EXPECT_NE(left[512 * SIDE + 1023], Value);
	EXPECT_EQ(right[512 * SIDE + 512], Value);
	UndoSystem::Undo();
	EditorFrames(1);
	const Vector<u16> undone = HotHeights(0, 0);
	ASSERT_EQ(undone.size(), left.size());
	EXPECT_NE(undone[512 * SIDE + 1024], Value);
}

#endif
