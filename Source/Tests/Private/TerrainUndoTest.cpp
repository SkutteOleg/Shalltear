#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "EditorConfig.h"
#include "Tiles/TileFile.h"

#include <cmath>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr std::string_view Ground = "project://Assets/New Terrain.slterrain";

	class TerrainUndoTest : public TerrainEditorFixture {
	protected:
		Vector<u16> FileHeights() const {
			TerrainTools::TileData data;
			str error;
			TerrainTools::LoadTile(Path(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile").generic_string()), data, error);
			return data.heights;
		}

		static Vector<u16> HotHeights() {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
			const TerrainTools::HotTile* tile = hot ? hot->Find(0, 0) : nullptr;
			return tile ? tile->data->heights : Vector<u16>{GetMemoryResource(MemTag::Editor)};
		}

		static f32 SettledHeight(f32 x, f32 z) {
			EditorFrames(3);
			return HoverHeight(x, z);
		}
	};

} // anonymous namespace

TEST_F(TerrainUndoTest, StrokeUndoesToTheByte) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Vector<u16> file = FileHeights();
	ASSERT_FALSE(file.empty());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2));
	ASSERT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Raise or Lower");
	ASSERT_NE(HotHeights(), file);

	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(HotHeights(), file);
}

TEST_F(TerrainUndoTest, RedoRestores) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Vector<u16> file = FileHeights();
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2));
	ASSERT_TRUE(StrokeAt(520.0f, 505.0f, 0.2, true));
	const Vector<u16> edited = HotHeights();
	ASSERT_NE(edited, file);

	for (u32 round = 0; round < 2; ++round) {
		ASSERT_TRUE(UndoSystem::Undo());
		ASSERT_TRUE(UndoSystem::Undo());
		EXPECT_EQ(HotHeights(), file) << "round " << round;
		ASSERT_TRUE(UndoSystem::Redo());
		ASSERT_TRUE(UndoSystem::Redo());
		EXPECT_EQ(HotHeights(), edited) << "round " << round;
	}
}

TEST_F(TerrainUndoTest, BoundDropsTheOldest) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	auto* general = Settings::DeclareCategory<EditorConfig::GeneralPreferences>("Editor/General", SettingScope::User);
	ASSERT_NE(general, nullptr);
	struct Restore {
		EditorConfig::GeneralPreferences* live;
		u32 megabytes;
		~Restore() { live->undoMemoryMegabytes = megabytes; }
	} restore{general, general->undoMemoryMegabytes};
	general->undoMemoryMegabytes = 1;
	ASSERT_TRUE(SetTerrainSetting<f32>("raiseLowerSize", 512.0f));
	EditorFrames(1);

	const u32 depth = UndoSystem::GetUndoDepth();
	for (u32 stroke = 0; stroke < 6; ++stroke) {
		ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.02));
	}
	EXPECT_LT(UndoSystem::GetUndoDepth(), depth + 6);
	EXPECT_GE(UndoSystem::GetUndoDepth(), 1u);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Raise or Lower");
	while (UndoSystem::CanUndo()) {
		EXPECT_EQ(UndoSystem::GetUndoLabel(), "Raise or Lower");
		ASSERT_TRUE(UndoSystem::Undo());
	}
}

TEST_F(TerrainUndoTest, UndoRederives) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const f32 flat = SettledHeight(512.0f, 512.0f);
	ASSERT_FALSE(std::isnan(flat));
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.3));
	const f32 raised = SettledHeight(512.0f, 512.0f);
	ASSERT_GT(raised, flat + 0.1f);

	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_NEAR(SettledHeight(512.0f, 512.0f), flat, 0.005f);
	ASSERT_TRUE(UndoSystem::Redo());
	EXPECT_NEAR(SettledHeight(512.0f, 512.0f), raised, 0.005f);
}

#endif
