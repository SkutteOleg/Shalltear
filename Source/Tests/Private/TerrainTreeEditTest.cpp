#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainTilesHarness.h"

#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorTasks.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include "Tiles/TileFile.h"

#include <shared_mutex>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr std::string_view Ground = "project://Assets/New Terrain.slterrain";
	constexpr std::string_view Post = "project://Assets/Post.prefab";
	constexpr u32 PAINT_TREES = 7;

	class TerrainTreeEditTest : public TerrainTilesFixture {
	protected:
		struct PanelRig {
			UITest::MockFontSystem fonts;
			UI::Context context;

			PanelRig() : context(Desc(), &fonts) { EditorTheme::ApplyToContext(context); }
			~PanelRig() { SceneViewTools::ReleasePanel(&fonts); }

			bool Build() {
				if (!SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts)) {
					return false;
				}
				context.Update();
				return true;
			}

			void Refresh() {
				SceneViewTools::RefreshPanel(context, &fonts);
				context.Update();
			}

			bool Click(std::string_view text) {
				const UI::ElementHandle found = UITest::FindByText(context, context.GetRoot(), text);
				if (!context.IsAlive(found)) {
					return false;
				}
				UITest::ClickElement(context, found);
				context.Update();
				return true;
			}

			bool AddTree() {
				const bool picked = Click("+") && Click("Assets/Post.prefab");
				Refresh();
				return picked;
			}

			static UI::ContextDesc Desc() {
				UI::ContextDesc desc;
				desc.sizePx = {600, 2000};
				return desc;
			}
		};

		struct InspectorRig {
			UITest::MockFontSystem fonts;
			UI::Context context;
			UI::ElementHandle root;
			Handle<EditorPanel> panel;

			InspectorRig() : context(PanelRig::Desc(), &fonts) {
				EditorTheme::ApplyToContext(context);
				panel = PanelManager::OpenPanel(TypeRegistry::FindType(StringHash("InspectorPanel")));
				root = context.CreateElement();
				context.AppendChild(context.GetRoot(), root);
				panel.Get()->BuildContent(context, root);
				context.Update();
			}

			void Tick() {
				panel.Get()->OnTick(1.0f / 60.0f);
				context.Update();
			}

			bool ClickRowButton(std::string_view row, EditorIcons::Icon icon) {
				const UI::Element* name = context.GetElement(UITest::FindByText(context, root, row));
				const UI::ElementHandle button = name ? UITest::FindByIcon(context, context.MakeHandle(name->parent), EditorIcons::GetGlyph(icon)) : UI::ElementHandle{};
				if (!context.IsAlive(button)) {
					return false;
				}
				UITest::ClickElement(context, button);
				return true;
			}

			bool ClickText(std::string_view text) {
				const UI::ElementHandle found = UITest::FindByText(context, context.GetRoot(), text);
				if (!context.IsAlive(found)) {
					return false;
				}
				UITest::ClickElement(context, found);
				return true;
			}
		};

		bool StagePost() {
			const Handle<SceneObject> post = SceneSystem::CreateObject("Post", _scene);
			const bool saved = SceneSystem::SavePrefab(post, Path(str(Post))).IsValid();
			SceneSystem::Destroy(post);
			SceneSystem::EndFrame();
			return saved;
		}

		bool Start() {
			if (!Loaded() || !MakeEditableGround().IsValid() || !StagePost()) {
				return false;
			}
			return SceneViewTools::Activate("Terrain", PAINT_TREES);
		}

		static Vector<TerrainTreeKind> Kinds() {
			Vector<TerrainTreeKind> out{GetMemoryResource(MemTag::Editor)};
			Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
			const FieldInfo* field = terrain ? FindField(terrain->GetType(), StringHash("trees")) : nullptr;
			if (field && field->container && field->addrFn) {
				void* list = field->addrFn(terrain);
				for (size_t at = 0; at < field->container->sizeFn(list); ++at) {
					out.push_back(*static_cast<const TerrainTreeKind*>(field->container->atFn(list, at)));
				}
			}
			if (terrain) {
				AssetDatabase::UnloadAsset(terrain);
			}
			return out;
		}

		static u32 TreesOfKind(i32 kind, i32 tileX = 0, i32 tileZ = 0) {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
			if (!hot) {
				return 0;
			}
			std::shared_lock lock(hot->GetMutex());
			const TerrainTools::DecodedTile* data = hot->FindDataLocked(tileX, tileZ);
			u32 count = 0;
			for (size_t at = 0; data && at < data->trees.size(); ++at) {
				count += kind < 0 || data->trees[at].kind == kind ? 1u : 0u;
			}
			return count;
		}

		static bool StrokeWith(f32 x, f32 z, bool shift, bool control) {
			SceneViewTools::PointerEvent press = PointerAt(SceneViewTools::PointerKind::Press, x, z, shift);
			press.control = control;
			if (!SceneViewTools::RoutePointer(press)) {
				return false;
			}
			EditorFrames(4);
			SceneViewTools::PointerEvent release = PointerAt(SceneViewTools::PointerKind::Release, x, z, shift);
			release.control = control;
			const bool released = SceneViewTools::RoutePointer(release);
			EditorFrames(1);
			return released;
		}

		static bool TasksEnd() {
			return FramesUntil([]() {
				Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
				EditorTasks::GetActive(tasks);
				return tasks.empty();
			});
		}

		TerrainTools::TileData FileTile() const {
			TerrainTools::TileData data;
			str error;
			TerrainTools::LoadTile(Path(Physical("Assets/New Terrain.tiles/x0_z0.slterraintile").generic_string()), data, error);
			return data;
		}
	};

} // anonymous namespace

TEST_F(TerrainTreeEditTest, AddTreeIsOneStep) {
	ASSERT_TRUE(Start());
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(rig.AddTree());
	const Vector<TerrainTreeKind> added = Kinds();
	ASSERT_EQ(added.size(), 1u);
	EXPECT_FALSE(added[0].IsFree());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Add Tree");
	EXPECT_EQ(TerrainSetting<u32>("paintTreesKind"), 0u);
	ASSERT_TRUE(rig.AddTree());
	EXPECT_EQ(Kinds().size(), 2u);
	EXPECT_EQ(TerrainSetting<u32>("paintTreesKind"), 1u);
	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(Kinds().empty());
	ASSERT_TRUE(UndoSystem::Redo());
	EXPECT_EQ(Kinds().size(), 1u);
}

TEST_F(TerrainTreeEditTest, PlaceNeedsATree) {
	ASSERT_TRUE(Start());
	const u32 depth = UndoSystem::GetUndoDepth();
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, 500.0f, 500.0f));
	EXPECT_EQ(SceneViewTools::GetStatus(), "Add a tree to place (the + under Trees)");
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, 500.0f, 500.0f));
	EditorFrames(1);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	EXPECT_EQ(TreesOfKind(-1), 0u);
}

TEST_F(TerrainTreeEditTest, ShiftAndCtrlRemove) {
	ASSERT_TRUE(Start());
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.AddTree());
		ASSERT_TRUE(rig.AddTree());
	}
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTreesSize", 40.0f));
	ASSERT_TRUE(SetTerrainSetting<u32>("paintTreesKind", 0u));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Paint Trees");
	ASSERT_TRUE(SetTerrainSetting<u32>("paintTreesKind", 1u));
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	const u32 first = TreesOfKind(0);
	const u32 second = TreesOfKind(1);
	ASSERT_GT(first, 0u);
	ASSERT_GT(second, 0u);

	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, true));
	EXPECT_EQ(TreesOfKind(0), first);
	EXPECT_EQ(TreesOfKind(1), 0u);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(TreesOfKind(1), second);

	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, true, false));
	EXPECT_EQ(TreesOfKind(-1), 0u);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(TreesOfKind(0), first);
	EXPECT_EQ(TreesOfKind(1), second);
}

TEST_F(TerrainTreeEditTest, MassPlaceIsOneStep) {
	ASSERT_TRUE(Start());
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(rig.AddTree());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(rig.Click("Mass Place Trees..."));
	ASSERT_TRUE(rig.Click("Place"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_EQ(TreesOfKind(0), TerrainSetting<u32>("massPlaceCount"));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Mass Place Trees");
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(TreesOfKind(-1), 0u);
}

TEST_F(TerrainTreeEditTest, RemoveClearsTheTrees) {
	ASSERT_TRUE(Start());
	const u32 depth = UndoSystem::GetUndoDepth();
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.AddTree());
	}
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	ASSERT_GT(TreesOfKind(0), 0u);

	InspectorRig inspector;
	inspector.Tick();
	ASSERT_TRUE(inspector.ClickRowButton("Tree 1", EditorIcons::Glyph::More));
	ASSERT_TRUE(inspector.ClickText("Remove Tree..."));
	ASSERT_TRUE(inspector.ClickText("Remove (cannot be undone)"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_TRUE(Kinds().empty());
	EXPECT_TRUE(FileTile().trees.empty());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
	ASSERT_NE(terrain, nullptr);
	EXPECT_FALSE(EditorAssetOps::IsDirty(Handle<Asset>(terrain)));
	AssetDatabase::UnloadAsset(terrain);
	for (u32 frame = 0; frame < 3; ++frame) {
		inspector.Tick();
	}
	EXPECT_FALSE(inspector.context.IsAlive(UITest::FindByText(inspector.context, inspector.root, "Tree 1")));
}

TEST_F(TerrainTreeEditTest, MassPlaceOverSelectedTiles) {
	ASSERT_TRUE(Start());
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.AddTree());
	}
	ASSERT_TRUE(SceneViewTools::SetMode(TILES_MODE));
	ASSERT_TRUE(PressAt(1536.0f, 512.0f));
	ASSERT_EQ(TileList().size(), 2u);
	ASSERT_TRUE(SetTerrainSetting<u32>("massPlaceCount", 40u));
	TilesRig tiles;
	tiles.ClickCell(1, 0);
	tiles.RightClickCell(1, 0);
	ASSERT_TRUE(tiles.Click("Mass Place Trees..."));
	ASSERT_TRUE(tiles.Click("Place"));
	EditorFrames(1);
	EXPECT_EQ(TreesOfKind(0, 1, 0), 40u);
	EXPECT_EQ(TreesOfKind(0, 0, 0), 0u);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Mass Place Trees");
}

#endif
