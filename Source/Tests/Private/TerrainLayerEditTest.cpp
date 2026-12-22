#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorGizmos.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorTasks.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "Tiles/TileFile.h"

#include <algorithm>
#include <cmath>
#include <format>

using namespace Shalltear;
using namespace TerrainEditorTest;

namespace {

	constexpr std::string_view Ground = "project://Assets/New Terrain.slterrain";
	constexpr u32 PAINT_TEXTURE = 5;
	constexpr u32 CELLS_PER_ROW = 6;

	class TerrainLayerEditTest : public TerrainEditorFixture {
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
				const UI::ElementHandle accept = UITest::FindByText(context, context.GetRoot(), text);
				if (!context.IsAlive(accept)) {
					return false;
				}
				UITest::ClickElement(context, accept);
				return true;
			}
		};

		static Guid MakeLayer(std::string_view name) {
			const Guid guid = AssetDatabase::CreateAsset(Path(std::format("project://Assets/{}.slterrainlayer", name)), StringHash("TerrainLayer"));
			if (Asset* loaded = guid.IsValid() ? AssetDatabase::LoadAssetByGuid(guid) : nullptr) {
				AssetDatabase::SaveAsset(loaded);
				AssetDatabase::UnloadAsset(loaded);
			}
			return guid;
		}

		static Vector<Guid> TerrainLayers() {
			Vector<Guid> out{GetMemoryResource(MemTag::Editor)};
			Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
			const FieldInfo* field = terrain ? FindField(terrain->GetType(), StringHash("layers")) : nullptr;
			if (field && field->container && field->addrFn) {
				void* list = field->addrFn(terrain);
				for (size_t at = 0; at < field->container->sizeFn(list); ++at) {
					Handle<Asset> layer = *static_cast<const Handle<Asset>*>(field->container->atFn(list, at));
					out.push_back(layer.Get() ? layer.Get()->assetId : Guid{});
				}
			}
			if (terrain) {
				AssetDatabase::UnloadAsset(terrain);
			}
			return out;
		}

		static bool AddFromMenu(PanelRig& rig, std::string_view name) {
			if (!rig.Click("+") || !rig.Click("Add Layer")) {
				return false;
			}
			const bool picked = rig.Click(std::format("Assets/{}.slterrainlayer", name));
			rig.Refresh();
			return picked;
		}

		static bool ChooseCell(PanelRig& rig, u32 index) {
			const UI::Element* title = rig.context.GetElement(UITest::FindByText(rig.context, rig.context.GetRoot(), "Layers"));
			const UI::ElementHandle grid = title ? rig.context.MakeHandle(title->nextSibling) : UI::ElementHandle{};
			const UI::ElementHandle row = UITest::NthChildOf(rig.context, grid, index / CELLS_PER_ROW);
			const UI::ElementHandle cell = UITest::NthChildOf(rig.context, row, index % CELLS_PER_ROW);
			if (!rig.context.IsAlive(cell)) {
				return false;
			}
			UITest::ClickElement(rig.context, cell);
			return true;
		}

		static bool RemoveFirstLayer() {
			InspectorRig inspector;
			inspector.Tick();
			return inspector.ClickRowButton("Layer 1", EditorIcons::Glyph::More) && inspector.ClickText("Remove Layer...") &&
				   inspector.ClickText("Remove (cannot be undone)") && TasksEnd();
		}

		static bool ShiftClickAt(f32 x, f32 z) {
			const bool pressed = SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, x, z, true));
			SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, x, z, true));
			EditorFrames(1);
			return pressed;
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

		static str Status(f32 x, f32 z) {
			SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Hover, x, z));
			return str(SceneViewTools::GetStatus());
		}

		static bool Shows(f32 x, f32 z, std::string_view layer) { return Status(x, z).find(layer) != str::npos; }
	};

} // anonymous namespace

TEST_F(TerrainLayerEditTest, AddLayerIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Guid rock = MakeLayer("Rock");
	ASSERT_TRUE(rock.IsValid());
	const Vector<Guid> before = TerrainLayers();
	ASSERT_EQ(before.size(), 1u);
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(AddFromMenu(rig, "Rock"));
	ASSERT_EQ(TerrainLayers().size(), 2u);
	EXPECT_EQ(TerrainLayers()[1], rock);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Add Layer");
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
	ASSERT_TRUE(rig.Click("+"));
	rig.Click("Add Layer");
	EXPECT_FALSE(rig.context.IsAlive(UITest::FindByText(rig.context, rig.context.GetRoot(), "Assets/Rock.slterrainlayer")));

	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(TerrainLayers(), before);
	ASSERT_TRUE(UndoSystem::Redo());
	EXPECT_EQ(TerrainLayers().size(), 2u);
}

TEST_F(TerrainLayerEditTest, FirstLayerFillsTheTerrain) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(MakeLayer("Rock").IsValid());
	ASSERT_TRUE(RemoveFirstLayer());
	ASSERT_TRUE(TerrainLayers().empty());
	EXPECT_FALSE(Shows(450.0f, 560.0f, "Default"));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(AddFromMenu(rig, "Rock"));
	EXPECT_TRUE(FramesUntil([]() { return Shows(450.0f, 560.0f, "Rock") && Shows(560.0f, 450.0f, "Rock"); })) << Status(560.0f, 450.0f);
	EXPECT_TRUE(FileTile().weights.empty());
}

TEST_F(TerrainLayerEditTest, ShiftClickChoosesTheLayer) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(MakeLayer("Rock").IsValid());
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTextureOpacity", 100.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(AddFromMenu(rig, "Rock"));
	ASSERT_TRUE(ChooseCell(rig, 1));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.1));
	ASSERT_TRUE(FramesUntil([]() { return Shows(500.0f, 500.0f, "Rock"); })) << Status(500.0f, 500.0f);

	ASSERT_TRUE(ChooseCell(rig, 0));
	ASSERT_EQ(TerrainSetting<u32>("paintTextureLayer"), 0u);
	const u32 depth = UndoSystem::GetUndoDepth();
	EXPECT_TRUE(ShiftClickAt(500.0f, 500.0f));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	EXPECT_TRUE(ShiftClickAt(800.0f, 800.0f));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 0u);

	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 0u);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Comma, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
}

TEST_F(TerrainLayerEditTest, NinthLayerShowsTheNotice) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTextureSize", 6.0f));
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTextureOpacity", 100.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	for (u32 layer = 1; layer <= 8; ++layer) {
		const str name = std::format("Layer{}", layer);
		ASSERT_TRUE(MakeLayer(name).IsValid());
		ASSERT_TRUE(AddFromMenu(rig, name)) << name;
	}
	ASSERT_EQ(TerrainLayers().size(), 9u);
	Vector<DebugLine> lines{GetMemoryResource(MemTag::Debug)};
	Vector<DebugLine> overlay{GetMemoryResource(MemTag::Debug)};
	const Color32 warn = EditorTheme::GetColor32(EditorTheme::ColorToken::StatusWarn);
	const auto flashed = [&]() {
		lines.clear();
		overlay.clear();
		GizmoDrawContext draw;
		draw.lines = &lines;
		draw.overlayLines = &overlay;
		SceneViewTools::Draw(draw);
		return std::count_if(overlay.begin(), overlay.end(), [&](const DebugLine& line) { return line.color == warn; });
	};
	for (u32 layer = 1; layer <= 7; ++layer) {
		ASSERT_TRUE(ChooseCell(rig, layer));
		ASSERT_TRUE(StrokeAt(20.0f + 25.0f * static_cast<f32>(layer), 128.0f, 0.05)) << layer;
		EXPECT_EQ(flashed(), 0) << layer;
	}
	ASSERT_TRUE(ChooseCell(rig, 8));
	ASSERT_TRUE(SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, 128.0f, 40.0f)));
	EditorFrames(2);
	EXPECT_EQ(SceneViewTools::GetStatus(), "8 layers on this page (weakest dropped)");
	EXPECT_EQ(flashed(), 256);
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, 128.0f, 40.0f));
	EditorFrames(1);
	EXPECT_EQ(SceneViewTools::GetStatus(), "8 layers on this page (weakest dropped)");
	EXPECT_TRUE(FramesUntil([&]() { return flashed() == 0; }));
}

TEST_F(TerrainLayerEditTest, RemoveAsksThenRemapsTheFiles) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Guid rock = MakeLayer("Rock");
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTextureOpacity", 100.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(AddFromMenu(rig, "Rock"));
		ASSERT_TRUE(ChooseCell(rig, 1));
	}
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.1));
	ASSERT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	ASSERT_TRUE(FileTile().weights.empty());

	InspectorRig inspector;
	inspector.Tick();
	ASSERT_TRUE(inspector.ClickRowButton("Layer 1", EditorIcons::Glyph::More));
	ASSERT_TRUE(inspector.ClickText("Remove Layer..."));
	EXPECT_EQ(TerrainLayers().size(), 2u);
	ASSERT_TRUE(inspector.ClickText("Remove (cannot be undone)"));
	ASSERT_TRUE(TasksEnd());
	ASSERT_EQ(TerrainLayers().size(), 1u);
	EXPECT_EQ(TerrainLayers()[0], rock);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth - 1);
	EXPECT_TRUE(FileTile().weights.empty());
	EXPECT_TRUE(FramesUntil([]() { return Shows(540.0f, 470.0f, "Rock"); })) << Status(540.0f, 470.0f);
	Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
	ASSERT_NE(terrain, nullptr);
	EXPECT_FALSE(EditorAssetOps::IsDirty(Handle<Asset>(terrain)));
	AssetDatabase::UnloadAsset(terrain);
	for (u32 frame = 0; frame < 3; ++frame) {
		inspector.Tick();
	}
	EXPECT_TRUE(inspector.context.IsAlive(UITest::FindByText(inspector.context, inspector.root, "Layer 1")));
	EXPECT_FALSE(inspector.context.IsAlive(UITest::FindByText(inspector.context, inspector.root, "Layer 2")));
}

TEST_F(TerrainLayerEditTest, MoveUpKeepsEachArea) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Guid rock = MakeLayer("Rock");
	ASSERT_TRUE(SetTerrainSetting<f32>("paintTextureOpacity", 100.0f));
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(AddFromMenu(rig, "Rock"));
		ASSERT_TRUE(ChooseCell(rig, 1));
	}
	ASSERT_TRUE(StrokeAt(500.0f, 500.0f, 0.1));
	InspectorRig inspector;
	inspector.Tick();
	ASSERT_TRUE(inspector.ClickRowButton("Layer 2", EditorIcons::Glyph::More));
	ASSERT_TRUE(inspector.ClickText("Move Up"));
	ASSERT_TRUE(TasksEnd());
	ASSERT_EQ(TerrainLayers().size(), 2u);
	EXPECT_EQ(TerrainLayers()[0], rock);
	const TerrainTools::TileData file = FileTile();
	ASSERT_EQ(file.weights.size(), 2u);
	const size_t side = static_cast<size_t>(std::lround(std::sqrt(static_cast<f64>(file.heights.size()))));
	EXPECT_EQ(file.weights[0].weights[500 * side + 500], 255);
	EXPECT_EQ(file.weights[1].weights[900 * side + 100], 255);
	EXPECT_TRUE(FramesUntil([]() { return Shows(500.0f, 500.0f, "Rock") && Shows(540.0f, 470.0f, "Default"); })) << Status(540.0f, 470.0f);
}

TEST_F(TerrainLayerEditTest, PaintNeedsALayer) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(RemoveFirstLayer());
	ASSERT_TRUE(TerrainLayers().empty());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	const u32 depth = UndoSystem::GetUndoDepth();
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, 500.0f, 500.0f));
	EXPECT_EQ(SceneViewTools::GetStatus(), "Add a layer to paint (the + under Layers)");
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, 500.0f, 500.0f));
	EditorFrames(2);
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Hover, 510.0f, 500.0f));
	EXPECT_EQ(SceneViewTools::GetStatus(), "Add a layer to paint (the + under Layers)");
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
	EXPECT_EQ(hot ? hot->GetHotCount() : 0u, 0u);
}

TEST_F(TerrainLayerEditTest, ReplaceLayerIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	const Guid rock = MakeLayer("Rock");
	const Vector<Guid> before = TerrainLayers();
	ASSERT_EQ(before.size(), 1u);
	InspectorRig inspector;
	inspector.Tick();
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(inspector.ClickRowButton("Layer 1", EditorIcons::Glyph::Picker));
	ASSERT_TRUE(inspector.ClickText("Assets/Rock.slterrainlayer"));
	ASSERT_EQ(TerrainLayers().size(), 1u);
	EXPECT_EQ(TerrainLayers()[0], rock);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Replace Layer");
	EXPECT_TRUE(FramesUntil([]() { return Shows(450.0f, 560.0f, "Rock"); })) << Status(450.0f, 560.0f);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(TerrainLayers(), before);
	EXPECT_TRUE(FramesUntil([]() { return Shows(450.0f, 560.0f, "Default"); })) << Status(450.0f, 560.0f);
}

TEST_F(TerrainLayerEditTest, CreateLayerWritesAnAsset) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(rig.Click("+"));
	ASSERT_TRUE(rig.Click("Create Layer..."));
	ASSERT_TRUE(rig.context.IsAlive(UITest::FindByText(rig.context, rig.context.GetRoot(), "Create Layer")));
	ASSERT_TRUE(rig.Click("Create"));
	const Guid made = AssetDatabase::LookupGuid(Path("project://Assets/New Layer.slterrainlayer"));
	ASSERT_TRUE(made.IsValid());
	EXPECT_TRUE(std::filesystem::exists(Physical("Assets/New Layer.slterrainlayer")));
	ASSERT_EQ(TerrainLayers().size(), 2u);
	EXPECT_EQ(TerrainLayers()[1], made);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Add Layer");
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
	rig.Refresh();
	EXPECT_TRUE(ChooseCell(rig, 0));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 0u);
	EXPECT_TRUE(ChooseCell(rig, 1));
	EXPECT_EQ(TerrainSetting<u32>("paintTextureLayer"), 1u);
}

TEST_F(TerrainLayerEditTest, DialogTextureShowsItsName) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_TEXTURE));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(rig.Click("+"));
	ASSERT_TRUE(rig.Click("Create Layer..."));
	const UI::ElementHandle field = UITest::FindByClass(rig.context, rig.context.GetRoot(), EditorTheme::Class::ObjectField, 0);
	ASSERT_TRUE(rig.context.IsAlive(field));
	const auto shows = [&](std::string_view text) { return rig.context.IsAlive(UITest::FindByText(rig.context, field, text)); };
	EXPECT_TRUE(shows("None (Texture)"));

	UITest::ClickElement(rig.context, UITest::FindByIcon(rig.context, field, EditorIcons::GetGlyph(EditorIcons::Glyph::Picker)));
	rig.context.Update();
	ASSERT_TRUE(rig.Click("engine://Terrain/Brushes/Splat.png"));
	EXPECT_TRUE(shows("Splat"));
	UITest::ClickElement(rig.context, UITest::FindByText(rig.context, field, "\xC3\x97"));
	EXPECT_TRUE(shows("None (Texture)"));
}

#endif
