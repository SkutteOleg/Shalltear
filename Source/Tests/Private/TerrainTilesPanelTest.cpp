#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr u32 SIDE = 1025;

	class TerrainTilesPanelTest : public TerrainTilesFixture {
	protected:
		bool ThreeTiles() {
			if (!MakeEditableGround().IsValid() || !SceneViewTools::Activate("Terrain", TILES_MODE)) {
				return false;
			}
			return PressAt(1536.0f, 512.0f) && PressAt(512.0f, 1536.0f) && TileList().size() == 3;
		}

		static bool DecodesSettle() {
			u64 seen = TerrainTools::GetTileDecodeCount();
			u32 still = 0;
			return FramesUntil([&seen, &still]() {
				const u64 now = TerrainTools::GetTileDecodeCount();
				still = now == seen ? still + 1 : 0;
				seen = now;
				return still >= 60;
			});
		}
	};

} // anonymous namespace

TEST_F(TerrainTilesPanelTest, ShowsEachTile) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(ThreeTiles());
	TilesRig tiles;
	EXPECT_EQ(tiles.Title(), "Terrain: 3 tile(s)");
	ASSERT_GT(tiles.Field("cellPx"), 4.0f);
	for (const auto& [x, z] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{0, 1}}) {
		tiles.Hover(x, z);
		EXPECT_EQ(tiles.Status(), std::format("Tile {}, {}", x, z));
	}
	tiles.Hover(1, 1);
	EXPECT_EQ(tiles.Status(), "Empty cell 1, 1");
	ASSERT_TRUE(SceneViewTools::SetMode(0));
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2));
	tiles.Hover(0, 0);
	EXPECT_EQ(tiles.Status(), "Tile 0, 0 (unsaved)");
	EXPECT_NE(tiles.Title().find("1 unsaved"), str::npos) << tiles.Title();
}

TEST_F(TerrainTilesPanelTest, ReadsNoTileHeights) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(ThreeTiles());
	ASSERT_TRUE(DecodesSettle());
	const u64 before = TerrainTools::GetTileDecodeCount();
	{
		TilesRig tiles;
		for (u32 frame = 0; frame < 30; ++frame) {
			tiles.Tick();
			EditorFrames(1);
		}
		tiles.Hover(1, 0);
		EXPECT_EQ(tiles.Status(), "Tile 1, 0");
		EXPECT_EQ(tiles.Title(), "Terrain: 3 tile(s)");
	}
	EXPECT_EQ(TerrainTools::GetTileDecodeCount(), before);
	ASSERT_TRUE(PressAt(-512.0f, 512.0f));
	EXPECT_GT(TerrainTools::GetTileDecodeCount(), before);
}

TEST_F(TerrainTilesPanelTest, DoubleClickFramesTheTile) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(ThreeTiles());
	SceneViewTools::Deactivate();
	AABB framed;
	SceneViewTools::TakeFrameRequest(framed);
	TilesRig tiles;
	tiles.ClickCell(1, 0);
	tiles.ClickCell(1, 0);
	ASSERT_TRUE(SceneViewTools::TakeFrameRequest(framed));
	EXPECT_FLOAT_EQ(framed.min.x, 1024.0f);
	EXPECT_FLOAT_EQ(framed.max.x, 2048.0f);
	EXPECT_FLOAT_EQ(framed.min.z, 0.0f);
	EXPECT_FLOAT_EQ(framed.max.z, 1024.0f);
	tiles.ClickCell(2, 0);
	tiles.ClickCell(2, 0);
	EXPECT_FALSE(SceneViewTools::TakeFrameRequest(framed));
}

TEST_F(TerrainTilesPanelTest, MenuActsOnTheSelection) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(ThreeTiles());
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 6.0f));
	TilesRig tiles;
	tiles.ClickCell(0, 0);
	tiles.ClickCell(1, 0, KeyMod::Ctrl);
	EXPECT_EQ(tiles.Status(), "Tile 1, 0");
	tiles.Inject(InputEventType::MouseMove, Vec2(1.0f, 1.0f));
	tiles.context.Update();
	tiles.Tick();
	EXPECT_EQ(tiles.Status(), "2 tile(s) + 0 empty cell(s) selected");
	const u32 depth = UndoSystem::GetUndoDepth();
	tiles.RightClickCell(1, 0);
	ASSERT_TRUE(tiles.Click("Flatten"));
	EditorFrames(1);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Flatten");
	const u16 target = static_cast<u16>(std::lround((6.0f + 128.0f) * 128.0f));
	for (const auto& [x, z] : {std::pair{0, 0}, std::pair{1, 0}}) {
		const Vector<u16> heights = HotHeights(x, z);
		ASSERT_EQ(heights.size(), static_cast<size_t>(SIDE) * SIDE) << x;
		EXPECT_TRUE(std::all_of(heights.begin(), heights.end(), [target](u16 sample) { return sample == target; })) << x;
	}
	const Vector<u16> above = HotHeights(0, 1);
	ASSERT_EQ(above.size(), static_cast<size_t>(SIDE) * SIDE);
	EXPECT_EQ(above[0], target);
	EXPECT_NE(above[512 * SIDE + 512], target);

	tiles.ClickCell(2, 0);
	EXPECT_EQ(tiles.Status(), "Empty cell 2, 0");
	tiles.RightClickCell(2, 0);
	ASSERT_TRUE(tiles.Click("Add Tiles"));
	EditorFrames(1);
	EXPECT_TRUE(std::filesystem::exists(TilePath(2, 0)));
	EXPECT_EQ(TileList().size(), 4u);
	tiles.Tick();
	tiles.RightClickCell(2, 0);
	ASSERT_TRUE(tiles.Click("Remove..."));
	ASSERT_TRUE(tiles.Click("Remove"));
	EditorFrames(1);
	EXPECT_FALSE(std::filesystem::exists(TilePath(2, 0)));
	EXPECT_EQ(TileList().size(), 3u);
}

#endif
