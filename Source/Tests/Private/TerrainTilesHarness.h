#pragma once

#include "TerrainEditorHarness.h"

#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Input/InputEvent.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorTasks.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "Tiles/TileFile.h"

#include <format>

namespace TerrainEditorTest {

	inline constexpr std::string_view TerrainPath = "project://Assets/New Terrain.slterrain";
	inline constexpr u32 TILES_MODE = 8;
	inline constexpr u32 PAINT_TEXTURE_MODE = 5;

	class TerrainTilesFixture : public TerrainEditorFixture {
	protected:
		struct ToolRig {
			UITest::MockFontSystem fonts;
			UI::Context context;

			ToolRig() : context(Desc(), &fonts) { EditorTheme::ApplyToContext(context); }
			~ToolRig() { SceneViewTools::ReleasePanel(&fonts); }

			bool Build() {
				if (!SceneViewTools::BuildPanel(context, context.GetRoot(), &fonts)) {
					return false;
				}
				context.Update();
				return true;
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
				desc.sizePx = {600, 900};
				return desc;
			}
		};

		struct TilesRig {
			UITest::MockFontSystem fonts;
			UI::Context context;
			UI::ElementHandle root;
			Handle<EditorPanel> panel;

			TilesRig() : context(Desc(), &fonts) {
				EditorTheme::ApplyToContext(context);
				panel = PanelManager::OpenPanel(TypeRegistry::FindType(StringHash("TerrainTilesPanel")));
				root = context.CreateElement();
				context.AppendChild(context.GetRoot(), root);
				UI::Style fill;
				fill.width = UI::Length::Percent(1.0f);
				fill.height = UI::Length::Percent(1.0f);
				fill.flexDirection = UI::FlexDirection::Column;
				context.SetStyle(root, fill);
				if (EditorPanel* live = panel.Get()) {
					live->BuildContent(context, root);
				}
				context.Update();
				Tick();
			}

			~TilesRig() {
				if (panel.IsValid()) {
					PanelManager::ClosePanel(panel);
					PanelManager::TickAll(0.0f);
				}
			}

			void Tick() {
				for (u32 round = 0; round < 2; ++round) {
					if (EditorPanel* live = panel.Get()) {
						live->OnTick(1.0f / 60.0f);
					}
					context.Update();
				}
			}

			f32 Field(std::string_view name) const {
				const EditorPanel* live = panel.Get();
				const FieldInfo* field = live ? FindField(live->GetType(), StringHash(name)) : nullptr;
				return field && field->addrFn ? *static_cast<const f32*>(field->addrFn(const_cast<EditorPanel*>(live))) : 0.0f;
			}

			Vec2 CellCenter(i32 x, i32 z) {
				const UI::ElementHandle map = UITest::FindByClass(context, root, StringHash("ed-terrain-tiles-map"), 0);
				const UI::Rect box = context.GetLayout(map).borderBox;
				const f32 cellPx = Field("cellPx");
				return Vec2(box.x + box.w * 0.5f + (static_cast<f32>(x) + 0.5f - Field("viewX")) * cellPx,
							box.y + box.h * 0.5f - (static_cast<f32>(z) + 0.5f - Field("viewZ")) * cellPx);
			}

			void Inject(InputEventType type, Vec2 at, KeyMod mods = KeyMod::None, MouseButton button = MouseButton::Left) {
				InputEvent event{};
				event.type = type;
				event.mods = mods;
				event.button = button;
				event.mousePosPx = Vec2I(static_cast<i32>(at.x), static_cast<i32>(at.y));
				context.InjectInput(event);
			}

			void Hover(i32 x, i32 z) {
				Inject(InputEventType::MouseMove, CellCenter(x, z));
				context.Update();
				Tick();
			}

			void ClickCell(i32 x, i32 z, KeyMod mods = KeyMod::None) {
				const Vec2 at = CellCenter(x, z);
				Inject(InputEventType::MouseMove, at, mods);
				Inject(InputEventType::MouseDown, at, mods);
				Inject(InputEventType::MouseUp, at, mods);
				context.Update();
				Tick();
			}

			void RightClickCell(i32 x, i32 z) {
				const Vec2 at = CellCenter(x, z);
				UITest::RightClickAt(context, static_cast<i32>(at.x), static_cast<i32>(at.y));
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

			str Text(std::string_view klass) {
				const UI::ElementHandle found = UITest::FindByClass(context, root, StringHash(klass), 0);
				return context.IsAlive(found) ? context.GetTextString(found) : str();
			}

			str Status() { return Text("ed-terrain-tiles-status"); }
			str Title() { return Text("ed-terrain-tiles-title"); }

			UI::ElementHandle FieldAfter(std::string_view label) {
				const UI::Element* name = context.GetElement(UITest::FindByText(context, context.GetRoot(), label));
				return name ? context.MakeHandle(name->nextSibling) : UI::ElementHandle{};
			}

			static UI::ContextDesc Desc() {
				UI::ContextDesc desc;
				desc.sizePx = {800, 700};
				return desc;
			}
		};

		static Vector<str> TileList() {
			Vector<str> out{GetMemoryResource(MemTag::Editor)};
			Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(TerrainPath))));
			const FieldInfo* field = terrain ? FindField(terrain->GetType(), StringHash("tiles")) : nullptr;
			if (field && field->container && field->addrFn) {
				void* list = field->addrFn(terrain);
				for (size_t at = 0; at < field->container->sizeFn(list); ++at) {
					out.push_back(*static_cast<const str*>(field->container->atFn(list, at)));
				}
			}
			if (terrain) {
				AssetDatabase::UnloadAsset(terrain);
			}
			return out;
		}

		template <typename T>
		static T AssetValue(std::string_view name) {
			T value{};
			Asset* terrain = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(str(TerrainPath))));
			const FieldInfo* field = terrain ? FindField(terrain->GetType(), StringHash(name)) : nullptr;
			if (field && field->addrFn) {
				value = *static_cast<const T*>(field->addrFn(terrain));
			}
			if (terrain) {
				AssetDatabase::UnloadAsset(terrain);
			}
			return value;
		}

		static bool AddRockLayer() {
			const Guid rock = AssetDatabase::CreateAsset(Path("project://Assets/Rock.slterrainlayer"), StringHash("TerrainLayer"));
			Asset* loaded = rock.IsValid() ? AssetDatabase::LoadAssetByGuid(rock) : nullptr;
			if (!loaded) {
				return false;
			}
			AssetDatabase::SaveAsset(loaded);
			AssetDatabase::UnloadAsset(loaded);
			if (!SceneViewTools::Activate("Terrain", PAINT_TEXTURE_MODE)) {
				return false;
			}
			ToolRig rig;
			return rig.Build() && rig.Click("+") && rig.Click("Add Layer") && rig.Click("Assets/Rock.slterrainlayer");
		}

		static bool PressAt(f32 x, f32 z, bool shift = false) {
			const bool pressed = SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Press, x, z, shift));
			SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Release, x, z, shift));
			EditorFrames(1);
			return pressed;
		}

		static str StatusAt(f32 x, f32 z, bool shift = false) {
			SceneViewTools::RoutePointer(PointerAt(SceneViewTools::PointerKind::Hover, x, z, shift));
			return str(SceneViewTools::GetStatus());
		}

		std::filesystem::path TilePath(i32 x, i32 z) const { return Physical(std::format("Assets/New Terrain.tiles/x{}_z{}.slterraintile", x, z)); }

		TerrainTools::TileData FileTile(i32 x, i32 z) const {
			TerrainTools::TileData data;
			str error;
			TerrainTools::LoadTile(Path(TilePath(x, z).generic_string()), data, error);
			return data;
		}

		static Vector<u16> HotHeights(i32 x, i32 z) {
			const std::shared_ptr<TerrainTools::HotTileSet> hot = HotTilesOf(TerrainPath);
			const TerrainTools::HotTile* tile = hot ? hot->Find(x, z) : nullptr;
			return tile && tile->data ? tile->data->heights : Vector<u16>{GetMemoryResource(MemTag::Editor)};
		}

		static bool TasksEnd() {
			return FramesUntil([]() {
				Vector<EditorTasks::TaskView> tasks{GetMemoryResource(MemTag::Editor)};
				EditorTasks::GetActive(tasks);
				return tasks.empty();
			});
		}

		static bool GroundHasItsAsset(Handle<SceneObject> ground) {
			SceneObject* live = ground.Get();
			const TypeInfo* type = TypeRegistry::FindType(StringHash("Terrain"));
			for (u32 index = 0; live && type && index < live->GetComponentCount(); ++index) {
				Component* component = live->GetComponentAt(index).Get();
				const FieldInfo* field = component && component->GetType() == type ? FindField(type, StringHash("_asset")) : nullptr;
				if (field && field->addrFn) {
					return static_cast<const Handle<Asset>*>(field->addrFn(component))->Get() != nullptr;
				}
			}
			return false;
		}

		static bool GroundAt(f32 x, f32 z) {
			return FramesUntil([x, z]() { return !std::isnan(HoverHeight(x, z)); });
		}
	};

} // namespace TerrainEditorTest
