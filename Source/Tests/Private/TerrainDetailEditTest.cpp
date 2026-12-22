#include "TestsPCH.h"

#ifdef SHALLTEAR_SHARED

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/Input/InputCodes.h"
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
	constexpr std::string_view Splat = "engine://Terrain/Brushes/Splat.png";
	constexpr std::string_view Cube = "engine://Meshes/Cube.primitive";
	constexpr std::string_view Rock = "Assets/Rock.glb : Meshes/Cube";
	constexpr u32 PAINT_DETAILS = 6;

	class TerrainDetailEditTest : public TerrainEditorFixture {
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

			bool Add(std::string_view entry, std::string_view asset) {
				const bool picked = Click("+") && Click(entry) && Click(asset);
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

			bool Replace(std::string_view detail, std::string_view mesh) {
				return ClickRowButton(detail, EditorIcons::Glyph::Picker) && ClickText(mesh) && Redraw();
			}

			bool PickMaterial(std::string_view detail, std::string_view material) {
				const UI::ElementHandle button = UITest::FindByIcon(context, MaterialRow(detail), EditorIcons::GetGlyph(EditorIcons::Glyph::Picker));
				if (!context.IsAlive(button)) {
					return false;
				}
				UITest::ClickElement(context, button);
				return ClickText(material) && Redraw();
			}

			bool ClearMaterial(std::string_view detail) {
				const UI::ElementHandle button = UITest::FindByText(context, MaterialRow(detail), "\xC3\x97");
				if (!context.IsAlive(button)) {
					return false;
				}
				UITest::ClickElement(context, button);
				return Redraw();
			}

			bool Shows(std::string_view text) { return context.IsAlive(UITest::FindByText(context, root, text)); }

			bool Redraw() {
				Tick();
				Tick();
				return true;
			}

			UI::ElementHandle MaterialRow(std::string_view detail) {
				const UI::Element* name = context.GetElement(UITest::FindByText(context, root, detail));
				const UI::Element* header = name ? context.GetElement(context.MakeHandle(name->parent)) : nullptr;
				return header ? context.MakeHandle(header->nextSibling) : UI::ElementHandle{};
			}

			bool TypeIntoRow(std::string_view row, const char* text) {
				const UI::Element* name = context.GetElement(UITest::FindByText(context, root, row));
				const UI::ElementHandle field =
					name ? UITest::FindByClass(context, context.MakeHandle(name->parent), StringHash("slt-number-input"), 0) : UI::ElementHandle{};
				if (!context.IsAlive(field)) {
					return false;
				}
				context.ClearFocus();
				context.SetFocus(field);
				for (const char* c = text; *c; ++c) {
					InputEvent typed{};
					typed.type = InputEventType::Text;
					typed.codepoint = static_cast<char32_t>(*c);
					context.InjectInput(typed);
				}
				InputEvent commit{};
				commit.type = InputEventType::KeyDown;
				commit.key = Key::Enter;
				context.InjectInput(commit);
				context.Update();
				context.ClearFocus();
				context.Update();
				return true;
			}
		};

		static Vector<TerrainDetail> Details() {
			Vector<TerrainDetail> out{GetMemoryResource(MemTag::Editor)};
			Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
			const FieldInfo* field = terrain ? FindField(terrain->GetType(), StringHash("details")) : nullptr;
			if (field && field->container && field->addrFn) {
				void* list = field->addrFn(terrain);
				for (size_t at = 0; at < field->container->sizeFn(list); ++at) {
					out.push_back(*static_cast<const TerrainDetail*>(field->container->atFn(list, at)));
				}
			}
			if (terrain) {
				AssetDatabase::UnloadAsset(terrain);
			}
			return out;
		}

		static Guid MaterialOf(size_t kind) {
			const Vector<TerrainDetail> details = Details();
			const MaterialAsset* material = kind < details.size() ? details[kind].material.Get() : nullptr;
			return material ? material->assetId : Guid{};
		}

		static Guid StageMaterial(const char* file) {
			const Path path(str("project://Assets/") + file);
			FileSystem::WriteTextFile(path, R"({"shader": "0000000000000000-0000000000000000"})");
			AssetDatabase::ScanProjectDirectory();
			return AssetDatabase::LookupGuid(path);
		}

		Guid StageRock() const {
			std::error_code ec;
			std::filesystem::copy_file(RepoDir("Source/Tests/Fixtures/Graphics/cube.glb"), Physical("Assets/Rock.glb"), ec);
			AssetDatabase::ScanProjectDirectory();
			Asset* model = AssetDatabase::LoadAsset(Path("project://Assets/Rock.glb"));
			if (!model) {
				return {};
			}
			Vector<AssetProduct> products{GetMemoryResource(MemTag::Editor)};
			AssetDatabase::GetProducts(model->assetId, products);
			AssetDatabase::UnloadAsset(model);
			for (const AssetProduct& product : products) {
				if (product.type == StringHash("MaterialAsset")) {
					return product.guid;
				}
			}
			return {};
		}

		static u8 DensityAt(u16 kind, i32 x, i32 z) {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(Ground);
			if (!hot) {
				return 0;
			}
			std::shared_lock lock(hot->GetMutex());
			const TerrainTools::DecodedTile* data = hot->FindDataLocked(0, 0);
			if (!data) {
				return 0;
			}
			for (const TerrainTools::TileDetailDensity& plane : data->details) {
				if (plane.kind == kind) {
					return plane.density[static_cast<size_t>(z) * hot->GetSide() + static_cast<size_t>(x)];
				}
			}
			return 0;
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

		static bool ChooseKind(PanelRig& rig, u32 cell) {
			const UI::Element* title = rig.context.GetElement(UITest::FindByText(rig.context, rig.context.GetRoot(), "Details"));
			const UI::ElementHandle grid = title ? rig.context.MakeHandle(title->nextSibling) : UI::ElementHandle{};
			const UI::ElementHandle row = UITest::NthChildOf(rig.context, grid, 0);
			const UI::ElementHandle found = UITest::NthChildOf(rig.context, row, cell);
			if (!rig.context.IsAlive(found)) {
				return false;
			}
			UITest::ClickElement(rig.context, found);
			return true;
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

TEST_F(TerrainDetailEditTest, AddGrassIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	const Vector<TerrainDetail> added = Details();
	ASSERT_EQ(added.size(), 1u);
	EXPECT_EQ(added[0].mode, TerrainDetailMode::Grass);
	EXPECT_TRUE(added[0].texture.IsValid());
	EXPECT_FALSE(added[0].mesh.IsValid());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Add Grass Texture");
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 0u);

	ASSERT_TRUE(rig.Add("Add Detail Mesh", Cube));
	const Vector<TerrainDetail> both = Details();
	ASSERT_EQ(both.size(), 2u);
	EXPECT_EQ(both[1].mode, TerrainDetailMode::Mesh);
	EXPECT_TRUE(both[1].mesh.IsValid());
	EXPECT_FALSE(both[1].material.IsValid());
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 1u);

	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(Details().empty());
	ASSERT_TRUE(UndoSystem::Redo());
	EXPECT_EQ(Details().size(), 1u);
}

TEST_F(TerrainDetailEditTest, PaintNeedsADetail) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	const u32 depth = UndoSystem::GetUndoDepth();
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, 500.0f, 500.0f));
	EXPECT_EQ(SceneViewTools::GetStatus(), "Add a detail to paint (the + under Details)");
	SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, 500.0f, 500.0f));
	EditorFrames(1);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
}

TEST_F(TerrainDetailEditTest, StrokePaintsTheChosenDetail) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
		ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
		ASSERT_TRUE(ChooseKind(rig, 0));
	}
	ASSERT_TRUE(SetTerrainSetting<f32>("paintDetailsOpacity", 50.0f));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Paint Details");
	EXPECT_NEAR(DensityAt(0, 500, 500), 128, 1);
	EXPECT_EQ(DensityAt(1, 500, 500), 0);
	EXPECT_EQ(DensityAt(0, 540, 500), 0);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(DensityAt(0, 500, 500), 0);
}

TEST_F(TerrainDetailEditTest, ShiftAndCtrlErase) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	ASSERT_TRUE(ChooseKind(rig, 0));
	rig.Refresh();
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	ASSERT_EQ(DensityAt(0, 500, 500), 255);
	ASSERT_EQ(DensityAt(1, 500, 500), 255);

	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, true, false));
	EXPECT_EQ(DensityAt(0, 500, 500), 0);
	EXPECT_EQ(DensityAt(1, 500, 500), 255);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(DensityAt(0, 500, 500), 255);

	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, true));
	EXPECT_EQ(DensityAt(0, 500, 500), 0);
	EXPECT_EQ(DensityAt(1, 500, 500), 0);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(DensityAt(0, 500, 500), 255);
	EXPECT_EQ(DensityAt(1, 500, 500), 255);
}

TEST_F(TerrainDetailEditTest, KeysStepOverFreePlaces) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	PanelRig rig;
	ASSERT_TRUE(rig.Build());
	ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	ASSERT_TRUE(rig.Add("Add Detail Mesh", Cube));
	ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	{
		InspectorRig inspector;
		inspector.Tick();
		ASSERT_TRUE(inspector.ClickRowButton("Detail 2", EditorIcons::Glyph::More));
		ASSERT_TRUE(inspector.ClickText("Remove Detail..."));
		ASSERT_TRUE(inspector.ClickText("Remove (cannot be undone)"));
		ASSERT_TRUE(TasksEnd());
	}
	ASSERT_EQ(Details().size(), 3u);
	EXPECT_TRUE(Details()[1].IsFree());
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 0u);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Period, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 2u);
	ASSERT_TRUE(SceneViewTools::RouteKey(Key::Comma, true, false));
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 0u);

	rig.Refresh();
	ASSERT_TRUE(rig.Add("Add Detail Mesh", Cube));
	EXPECT_EQ(Details().size(), 3u);
	EXPECT_EQ(Details()[1].mode, TerrainDetailMode::Mesh);
	EXPECT_EQ(TerrainSetting<u32>("paintDetailsKind"), 1u);
}

TEST_F(TerrainDetailEditTest, DensityFieldIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	}
	InspectorRig inspector;
	inspector.Tick();
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(inspector.TypeIntoRow("Density", "9"));
	ASSERT_EQ(Details().size(), 1u);
	EXPECT_FLOAT_EQ(Details()[0].density, 9.0f);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Edit Detail");
	ASSERT_TRUE(inspector.TypeIntoRow("Max Height", "99"));
	EXPECT_FLOAT_EQ(Details()[0].maxHeight, 16.0f);
	ASSERT_TRUE(UndoSystem::Undo());
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_FLOAT_EQ(Details()[0].density, TerrainDetail{}.density);
	inspector.Tick();
	inspector.Tick();
	EXPECT_TRUE(inspector.context.IsAlive(UITest::FindByText(inspector.context, inspector.root, "Detail 1")));
}

TEST_F(TerrainDetailEditTest, MaterialIsOneStep) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	const Guid moss = StageMaterial("Moss.mat");
	ASSERT_TRUE(moss.IsValid());
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	}
	InspectorRig inspector;
	inspector.Tick();
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(inspector.PickMaterial("Detail 1", "Assets/Moss.mat"));
	EXPECT_EQ(MaterialOf(0), moss);
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	EXPECT_EQ(UndoSystem::GetUndoLabel(), "Edit Detail");
	EXPECT_TRUE(inspector.Shows("Moss"));
	ASSERT_TRUE(inspector.ClearMaterial("Detail 1"));
	EXPECT_FALSE(MaterialOf(0).IsValid());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 2);
	EXPECT_FALSE(inspector.Shows("Moss"));
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(MaterialOf(0), moss);
	ASSERT_TRUE(UndoSystem::Undo());
	EXPECT_FALSE(MaterialOf(0).IsValid());
}

TEST_F(TerrainDetailEditTest, MeshBringsItsMaterial) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	const Guid imported = StageRock();
	const Guid moss = StageMaterial("Moss.mat");
	ASSERT_TRUE(imported.IsValid());
	ASSERT_TRUE(moss.IsValid());
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Detail Mesh", Rock));
	}
	ASSERT_EQ(Details().size(), 1u);
	EXPECT_EQ(MaterialOf(0), imported);
	EXPECT_EQ(Details()[0].healthyColor, Color::White());
	EXPECT_EQ(Details()[0].dryColor, Color::White());

	InspectorRig inspector;
	inspector.Tick();
	EXPECT_TRUE(inspector.Shows("Cube"));
	EXPECT_FALSE(inspector.Shows("Missing"));
	const u32 depth = UndoSystem::GetUndoDepth();
	ASSERT_TRUE(inspector.Replace("Detail 1", Cube));
	EXPECT_FALSE(MaterialOf(0).IsValid());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth + 1);
	ASSERT_TRUE(inspector.Replace("Detail 1", Rock));
	EXPECT_EQ(MaterialOf(0), imported);
	ASSERT_TRUE(inspector.PickMaterial("Detail 1", "Assets/Moss.mat"));
	ASSERT_TRUE(inspector.Replace("Detail 1", Cube));
	EXPECT_EQ(MaterialOf(0), moss);
}

TEST_F(TerrainDetailEditTest, RemoveNamesTheSubAsset) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	ASSERT_TRUE(StageRock().IsValid());
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Detail Mesh", Rock));
	}
	InspectorRig inspector;
	inspector.Tick();
	ASSERT_TRUE(inspector.ClickRowButton("Detail 1", EditorIcons::Glyph::More));
	ASSERT_TRUE(inspector.ClickText("Remove Detail..."));
	EXPECT_TRUE(inspector.context.IsAlive(UITest::FindByTextContaining(inspector.context, inspector.context.GetRoot(), "the detail Cube from")));
}

TEST_F(TerrainDetailEditTest, RemoveClearsTheDensity) {
	ASSERT_TRUE(Loaded());
	ASSERT_TRUE(MakeEditableGround().IsValid());
	ASSERT_TRUE(SceneViewTools::Activate("Terrain", PAINT_DETAILS));
	const u32 depth = UndoSystem::GetUndoDepth();
	{
		PanelRig rig;
		ASSERT_TRUE(rig.Build());
		ASSERT_TRUE(rig.Add("Add Grass Texture", Splat));
	}
	ASSERT_TRUE(StrokeWith(500.0f, 500.0f, false, false));
	ASSERT_EQ(DensityAt(0, 500, 500), 255);

	InspectorRig inspector;
	inspector.Tick();
	ASSERT_TRUE(inspector.ClickRowButton("Detail 1", EditorIcons::Glyph::More));
	ASSERT_TRUE(inspector.ClickText("Remove Detail..."));
	ASSERT_TRUE(inspector.ClickText("Remove (cannot be undone)"));
	ASSERT_TRUE(TasksEnd());
	EXPECT_TRUE(Details().empty());
	EXPECT_TRUE(FileTile().details.empty());
	EXPECT_EQ(UndoSystem::GetUndoDepth(), depth);
	Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(Ground))));
	ASSERT_NE(terrain, nullptr);
	EXPECT_FALSE(EditorAssetOps::IsDirty(Handle<Asset>(terrain)));
	AssetDatabase::UnloadAsset(terrain);
	for (u32 frame = 0; frame < 3; ++frame) {
		inspector.Tick();
	}
	EXPECT_FALSE(inspector.context.IsAlive(UITest::FindByText(inspector.context, inspector.root, "Detail 1")));
}

#endif
