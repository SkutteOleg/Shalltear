#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Editor/PlayModeController.h"

#include "Tiles/TileFile.h"

#include <cmath>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr std::string_view Ground = "project://Assets/New Terrain.slterrain";
	constexpr std::string_view GroundTile = "project://Assets/New Terrain.tiles/x0_z0.slterraintile";

	class TerrainHotTileTest : public TerrainEditorFixture {
	protected:
		static bool IsDirty(std::string_view path) {
			Asset* loaded = AssetDatabase::FindLoadedByGuid(AssetDatabase::LookupGuid(Path(str(path))));
			return loaded && EditorAssetOps::IsDirty(Handle<Asset>(loaded));
		}

		static void Toggle(PlayModeController& play) {
			play.RequestToggle();
			play.BeginFrameTick();
			play.PumpMainThread();
		}
	};

} // anonymous namespace

TEST_F(TerrainHotTileTest, FirstEditDirtiesTheAsset) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
	ASSERT_NE(hot, nullptr);
	EXPECT_FALSE(hot->IsHot(0, 0));
	EXPECT_FALSE(IsDirty(GroundTile));

	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.1));
	EXPECT_TRUE(hot->IsHot(0, 0));
	EXPECT_TRUE(IsDirty(GroundTile));
	EXPECT_EQ(TerrainTools::CountDirtyHotTiles(), 1u);
	EditorFrames(5);
	EXPECT_TRUE(hot->IsHot(0, 0));
	EXPECT_TRUE(IsDirty(GroundTile));
}

TEST_F(TerrainHotTileTest, SaveWritesAndCools) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
	ASSERT_NE(hot, nullptr);
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2));
	ASSERT_TRUE(hot->IsHot(0, 0));
	const Vector<u16> edited = hot->Find(0, 0)->data->heights;
	const u64 cooled = hot->GetCoolSerial();

	EditorAssetOps::SaveAllDirty();
	EXPECT_FALSE(hot->IsHot(0, 0));
	EXPECT_GT(hot->GetCoolSerial(), cooled);
	EXPECT_FALSE(IsDirty(GroundTile));
	EXPECT_EQ(TerrainTools::CountDirtyHotTiles(), 0u);
	TerrainTools::TileData data;
	str error;
	ASSERT_TRUE(TerrainTools::LoadTile(Path(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile").generic_string()), data, error)) << error;
	EXPECT_EQ(data.heights, edited);
	u32 files = 0;
	for (const auto& entry : std::filesystem::directory_iterator(Physical("Assets/New Terrain.tiles"))) {
		const str name = entry.path().filename().string();
		EXPECT_TRUE(name == "x0_z0.slterraintile" || name == "x0_z0.slterraintile.meta") << name;
		++files;
	}
	EXPECT_LE(files, 2u);

	EditorFrames(3);
	EXPECT_GT(HoverHeight(512.0f, 512.0f), 0.1f);
}

TEST_F(TerrainHotTileTest, LimitAsksToSave) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SetTerrainSetting<u32>("unsavedTilesLimit", 1));
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.1));
	ASSERT_EQ(TerrainTools::CountDirtyHotTiles(), 1u);

	ASSERT_TRUE(MakeEditableGround().IsValid());
	const std::shared_ptr<TerrainTools::HotTileSet> second = HotTilesOf("project://Assets/New Terrain 1.slterrain");
	ASSERT_NE(second, nullptr);
	ASSERT_TRUE(SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, 512.0f, 512.0f)));
	EditorFrames(2);
	EXPECT_NE(SceneViewTools::GetStatus().find("Unsaved Tiles Limit"), std::string_view::npos) << SceneViewTools::GetStatus();
	ASSERT_TRUE(SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, 512.0f, 512.0f)));
	EXPECT_FALSE(second->IsHot(0, 0));
	EXPECT_EQ(TerrainTools::CountDirtyHotTiles(), 1u);

	EditorAssetOps::SaveAllDirty();
	EXPECT_EQ(TerrainTools::CountDirtyHotTiles(), 0u);
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.1));
	EXPECT_TRUE(second->IsHot(0, 0));
}

TEST_F(TerrainHotTileTest, PlayModeReadsUnsavedHeights) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.3));
	EditorFrames(3);
	const f32 raised = HoverHeight(512.0f, 512.0f);
	ASSERT_GT(raised, 0.1f);

	PlayModeController play;
	Toggle(play);
	ASSERT_TRUE(play.IsPlaying());
	SceneViewTools::Deactivate();
	ASSERT_TRUE(SceneViewTools::Activate("Terrain"));
	f32 seen = std::numeric_limits<f32>::quiet_NaN();
	ASSERT_TRUE(FramesUntil([&]() {
		seen = HoverHeight(512.0f, 512.0f);
		return !std::isnan(seen);
	}));
	EXPECT_NEAR(seen, raised, 0.005f);

	Toggle(play);
	EXPECT_FALSE(play.IsPlaying());
	const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
	ASSERT_NE(hot, nullptr);
	EXPECT_TRUE(hot->IsHot(0, 0));
	EXPECT_TRUE(IsDirty(GroundTile));
}

#endif
