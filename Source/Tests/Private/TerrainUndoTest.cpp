#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorGizmos.h"
#include "Shalltear/Editor/EditorTasks.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "EditorConfig.h"
#include "Tiles/TileFile.h"

#include <algorithm>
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

		Vector<u8> FileHoles() const {
			TerrainTools::TileData data;
			str error;
			TerrainTools::LoadTile(Path(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile").generic_string()), data, error);
			return data.holes;
		}

		static Vector<u16> HotHeights() {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
			const TerrainTools::HotTile* tile = hot ? hot->Find(0, 0) : nullptr;
			return tile ? tile->data->heights : Vector<u16>{GetMemoryResource(MemTag::Editor)};
		}

		static Vector<u8> HotHoles() {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
			const TerrainTools::HotTile* tile = hot ? hot->Find(0, 0) : nullptr;
			return tile ? tile->data->holes : Vector<u8>{GetMemoryResource(MemTag::Editor)};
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

TEST_F(TerrainUndoTest, EachModeUndoes) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.3));
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 6.0f));
	ASSERT_TRUE(SetTerrainSetting<f32>("stampHeight", 4.0f));
	struct Mode {
		u32 index;
		std::string_view label;
	};
	for (const Mode& mode : {Mode{1, "Set Height"}, Mode{2, "Smooth Height"}, Mode{3, "Stamp"}, Mode{4, "Paint Holes"}}) {
		ASSERT_TRUE(SceneViewTools::Activate("Terrain", mode.index)) << mode.label;
		const Vector<u16> heights = HotHeights();
		const Vector<u8> holes = HotHoles();
		const u32 depth = UndoSystem::GetUndoDepth();
		ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2)) << mode.label;
		ASSERT_EQ(UndoSystem::GetUndoDepth(), depth + 1) << mode.label;
		EXPECT_EQ(UndoSystem::GetUndoLabel(), mode.label);
		EXPECT_TRUE(HotHeights() != heights || HotHoles() != holes) << mode.label;
		ASSERT_TRUE(UndoSystem::Undo()) << mode.label;
		EXPECT_EQ(HotHeights(), heights) << mode.label;
		EXPECT_EQ(HotHoles(), holes) << mode.label;
	}
}

TEST_F(TerrainUndoTest, FlattenTileButtonIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.3));
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 2.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", 1));
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Hover, 512.0f, 512.0f));
	UITest::MockFontSystem fonts;
	UI::ContextDesc desc;
	desc.sizePx = {400, 600};
	UI::Context context(desc, &fonts);
	EditorTheme::ApplyToContext(context);
	ASSERT_TRUE(SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts));
	context.Update();
	const Vector<u16> raised = HotHeights();
	const u32 depth = UndoSystem::GetUndoDepth();
	const UI::ElementHandle button = UITest::FindByText(context, context.GetRoot(), "Flatten Tile");
	ASSERT_TRUE(context.IsAlive(button));
	UITest::ClickElement(context, button);
	ASSERT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Flatten Tile");
	const Vector<u16> flat = HotHeights();
	ASSERT_FALSE(flat.empty());
	EXPECT_NE(flat, raised);
	EXPECT_TRUE(std::all_of(flat.begin(), flat.end(), [&](u16 sample) { return sample == flat[0]; }));
	EXPECT_NEAR(SettledHeight(512.0f, 512.0f), 2.0f, 0.01f);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(HotHeights(), raised);
	SceneViewTools::ReleasePanel(&fonts);
}

TEST_F(TerrainUndoTest, FlattenAllForgetsTheStrokes) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.3));
	ASSERT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	const Vector<u16> before = FileHeights();
	ASSERT_FALSE(before.empty());
	ASSERT_TRUE(SetTerrainSetting<f32>("setHeightHeight", 3.0f));
	SceneViewTools::Deactivate();
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", 1));
	UITest::MockFontSystem fonts;
	UI::ContextDesc desc;
	desc.sizePx = {400, 600};
	UI::Context context(desc, &fonts);
	EditorTheme::ApplyToContext(context);
	ASSERT_TRUE(SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts));
	context.Update();
	const UI::ElementHandle button = UITest::FindByText(context, context.GetRoot(), "Flatten All");
	ASSERT_TRUE(context.IsAlive(button));
	UITest::ClickElement(context, button);
	context.Update();
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(FileHeights(), before);
	const UI::ElementHandle accept = UITest::FindByText(context, context.GetRoot(), "Flatten All (cannot be undone)");
	ASSERT_TRUE(context.IsAlive(accept));
	UITest::ClickElement(context, accept);
	ASSERT_TRUE(FramesUntil([]() {
		Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
		EditorTasks::GetActive(tasks);
		return tasks.empty();
	}));
	const Vector<u16> after = FileHeights();
	ASSERT_EQ(after.size(), before.size());
	EXPECT_NE(after, before);
	EXPECT_TRUE(std::all_of(after.begin(), after.end(), [&](u16 sample) { return sample == after[0]; }));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	EXPECT_TRUE(HotHeights().empty());
	EXPECT_TRUE(FramesUntil([]() { return std::abs(HoverHeight(512.0f, 512.0f) - 3.0f) < 0.01f; })) << HoverHeight(512.0f, 512.0f);
	SceneViewTools::ReleasePanel(&fonts);
}

TEST_F(TerrainUndoTest, FlattenAllKeepsUnsavedHoles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", 4));
	ASSERT_TRUE(StrokeAt(512.0f, 512.0f, 0.2));
	const Vector<u8> painted = HotHoles();
	ASSERT_TRUE(std::any_of(painted.begin(), painted.end(), [](u8 value) { return value != 0; }));
	ASSERT_TRUE(FileHoles().empty());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", 1));
	UITest::MockFontSystem fonts;
	UI::ContextDesc desc;
	desc.sizePx = {400, 600};
	UI::Context context(desc, &fonts);
	EditorTheme::ApplyToContext(context);
	ASSERT_TRUE(SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts));
	context.Update();
	UITest::ClickElement(context, UITest::FindByText(context, context.GetRoot(), "Flatten All"));
	context.Update();
	const UI::ElementHandle accept = UITest::FindByText(context, context.GetRoot(), "Flatten All (cannot be undone)");
	ASSERT_TRUE(context.IsAlive(accept));
	UITest::ClickElement(context, accept);
	ASSERT_TRUE(FramesUntil([]() {
		Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
		EditorTasks::GetActive(tasks);
		return tasks.empty();
	}));
	EXPECT_EQ(FileHoles(), painted);
	SceneViewTools::ReleasePanel(&fonts);
}

TEST_F(TerrainUndoTest, StampOutlineAtItsHeight) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SetTerrainSetting<f32>("stampHeight", 4.0f));
	ASSERT_TRUE(SetTerrainSetting<f32>("stampOpacity", 50.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", 3));
	const f32 ground = HoverHeight(512.0f, 512.0f);
	ASSERT_NEAR(ground, 0.0f, 0.01f);
	Vector<DebugLine> lines{GetMemoryResource(MemTag::Debug)};
	Vector<DebugLine> overlay{GetMemoryResource(MemTag::Debug)};
	GizmoDrawContext draw;
	draw.lines = &lines;
	draw.overlayLines = &overlay;
	SceneViewTools::Draw(draw);
	const auto at = [&overlay](f32 height) {
		return std::count_if(overlay.begin(), overlay.end(), [height](const DebugLine& line) { return std::abs(line.a.y - height) < 1e-3f; });
	};
	EXPECT_GT(at(0.0f), 0);
	EXPECT_GT(at(2.0f), 0);
	EXPECT_EQ(at(0.0f) + at(2.0f), static_cast<std::ptrdiff_t>(overlay.size()));
}

#endif
