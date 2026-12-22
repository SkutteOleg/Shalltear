#include "TerrainEditor.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Core/UI/DragDrop.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorDragData.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/ObjectField.h"
#include "Shalltear/Editor/PropertyDrawers.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Edit/HotTiles.h"
#include "TerrainRuntime.h"
#include "Tiles/TerrainExchangeDialogs.h"
#include "Tiles/TerrainTilesPanel.h"
#include "Tools/TerrainDetailOps.h"
#include "Tools/TerrainTreeOps.h"
#include "Tools/TerrainEditing.h"
#include "Tools/TerrainLayerOps.h"

#include <algorithm>
#include <format>
#include <functional>
#include <iterator>
#include <span>

namespace Shalltear::TerrainEditor {

	namespace {

		using EditorTheme::ColorToken;
		using EditorTheme::MetricToken;

		constexpr std::string_view RotationNote = "Terrain ignores rotation/scale";

		constexpr std::string_view DebugViews[] = {"None", "Wireframe", "Levels", "Pages", "Weights", "Normals"};
		static_assert(std::size(DebugViews) == static_cast<size_t>(TerrainImpl::TerrainDebugView::Normals) + 1, "1 row per debug view, in its order");

		const void* _owner = nullptr;

		Terrain* TerrainIn(Handle<Component> component) {
			Component* live = component.Get();
			return live && TypeRegistry::IsDerivedFrom(live->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(live) : nullptr;
		}

		f32 TextPx() {
			return EditorTheme::GetMetric(MetricToken::FontBody);
		}

		UI::ElementHandle Row(UI::Context& context, UI::ElementHandle parent, std::string_view label) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(parent, row);
			UI::Style rowStyle;
			rowStyle.flexDirection = UI::FlexDirection::Row;
			rowStyle.alignItems = UI::Align::Center;
			rowStyle.padding = {8.0f, 2.0f, 8.0f, 2.0f};
			context.SetStyle(row, rowStyle);
			UI::ElementHandle name = context.CreateElement();
			context.AppendChild(row, name);
			UI::Style nameStyle;
			nameStyle.width = UI::Length::Percent(0.4f);
			nameStyle.flexShrink = 0.0f;
			context.SetStyle(name, nameStyle);
			context.SetHoverable(name, false);
			context.SetText(name, UISystem::GetDefaultFont(), TextPx(), EditorTheme::GetColor(ColorToken::TextDim), label);
			return row;
		}

		UI::ElementHandle ValueRow(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view value) {
			UI::ElementHandle row = Row(context, parent, label);
			UI::ElementHandle text = context.CreateElement();
			context.AppendChild(row, text);
			context.SetHoverable(text, false);
			context.SetText(text, UISystem::GetDefaultFont(), TextPx(), EditorTheme::GetColor(ColorToken::Text), value);
			return text;
		}

		str Meters(f32 value) {
			return std::format("{:g} m", value);
		}

		void GridRows(UI::Context& context, UI::ElementHandle parent, const TerrainAsset& asset) {
			const u32 cells = TERRAIN_PAGE_CELLS * asset.tilePages;
			const f32 tileSize = static_cast<f32>(cells) * asset.spacing;
			ValueRow(context, parent, "Spacing", Meters(asset.spacing));
			ValueRow(context, parent, "Height Range", Meters(asset.heightStep * 65535.0f));
			ValueRow(context, parent, "Lowest Height", Meters(asset.heightBase));
			ValueRow(context, parent, "Tile Resolution", std::format("{} cells", cells));
			i32 lowX = 0;
			i32 lowZ = 0;
			i32 highX = -1;
			i32 highZ = -1;
			for (u32 index = 0; index < asset.GetTileCount(); ++index) {
				TerrainTileRef tile;
				if (!asset.GetTile(index, tile)) {
					continue;
				}
				const bool first = highX < lowX;
				lowX = first ? tile.x : std::min(lowX, tile.x);
				lowZ = first ? tile.z : std::min(lowZ, tile.z);
				highX = first ? tile.x : std::max(highX, tile.x);
				highZ = first ? tile.z : std::max(highZ, tile.z);
			}
			ValueRow(context, parent, "Tiles", std::format("{}", asset.GetTileCount()));
			const f32 width = highX < lowX ? 0.0f : static_cast<f32>(highX - lowX + 1) * tileSize;
			const f32 depth = highZ < lowZ ? 0.0f : static_cast<f32>(highZ - lowZ + 1) * tileSize;
			ValueRow(context, parent, "Size", std::format("{:g} by {:g} m", width, depth));
		}

		constexpr f32 THUMB_PX = 22.0f;

		bool TakesLayer(const UI::DragPayload& payload) {
			return payload.type == "Asset"_hash && payload.data.Is<AssetDragData>() &&
				   StringHash{payload.data.As<AssetDragData>().assetTypeHash} == TerrainLayer::GetReflectType()->name;
		}

		void PaintThumb(UI::Context& context, UI::ElementHandle thumb, const Guid& layer) {
			AssetPreviewEntry preview;
			if (context.IsAlive(thumb) && EditorPreviewStore::Request(layer, preview) && preview.texture.IsValid()) {
				UI::Style style = context.GetStyle(thumb);
				style.background = UI::Brush::ImageBrush(preview.texture, preview.sampler);
				context.SetStyle(thumb, style);
			}
		}

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		void OpenLayerChoices(UI::Context& context, std::span<const Guid> listed, std::function<void(const Guid&)> onPick) {
			Vector<AssetBrowserOps::AssignableAsset> layers{GetMemoryResource(MemTag::Editor)};
			AssetBrowserOps::CollectAssignableAssets(TerrainLayer::GetReflectType()->name, layers);
			Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
			for (const AssetBrowserOps::AssignableAsset& layer : layers) {
				if (std::find(listed.begin(), listed.end(), layer.guid) != listed.end()) {
					continue;
				}
				UI::Widgets::MenuItem item;
				item.label = layer.display;
				item.onSelect = [onPick, guid = layer.guid]() { onPick(guid); };
				items.push_back(std::move(item));
			}
			UI::Widgets::OpenMenu(context, context.GetPointerPosition(), {items.data(), items.size()}, UISystem::GetDefaultFont(), TextPx());
		}

		void OpenLayerOptions(UI::Context& context, u64 terrain, u32 index, u32 count) {
			UI::Widgets::MenuItem items[3];
			items[0].label = "Move Up";
			items[0].enabled = index > 0;
			items[0].onSelect = [terrain, index]() {
				if (Terrain* live = TerrainById(terrain)) {
					MoveLayer(*live, index, -1);
				}
			};
			items[1].label = "Move Down";
			items[1].enabled = index + 1 < count;
			items[1].onSelect = [terrain, index]() {
				if (Terrain* live = TerrainById(terrain)) {
					MoveLayer(*live, index, 1);
				}
			};
			items[2].label = "Remove Layer...";
			items[2].separatorBefore = true;
			UI::Context* contextPtr = &context;
			items[2].onSelect = [contextPtr, terrain, index]() { AskRemoveLayer(*contextPtr, terrain, index); };
			UI::Widgets::OpenMenu(context, context.GetPointerPosition(), items, UISystem::GetDefaultFont(), TextPx());
		}

		void LayerRows(UI::Context& context, UI::ElementHandle parent, u64 terrain, const TerrainAsset& asset) {
			Vector<Guid> layers{GetMemoryResource(MemTag::Editor)};
			ListLayers(asset, layers);
			UI::Context* contextPtr = &context;
			if (layers.empty()) {
				ValueRow(context, parent, "Layers", "None");
			}
			const u32 count = static_cast<u32>(layers.size());
			for (u32 index = 0; index < count; ++index) {
				const Guid guid = layers[index];
				UI::ElementHandle row = Row(context, parent, std::format("Layer {}", index + 1));
				UI::ElementHandle thumb = context.CreateElement();
				context.AppendChild(row, thumb);
				UI::Style thumbStyle;
				thumbStyle.width = UI::Length::Pixel(THUMB_PX);
				thumbStyle.height = UI::Length::Pixel(THUMB_PX);
				thumbStyle.flexShrink = 0.0f;
				thumbStyle.margin = {0.0f, 0.0f, 4.0f, 0.0f};
				thumbStyle.borderRadius = UI::Radii(EditorTheme::GetMetric(MetricToken::RadiusSm));
				context.SetStyle(thumb, thumbStyle);
				context.SetHoverable(thumb, false);
				PaintThumb(context, thumb, guid);
				PropertyDrawers::SetRowRefresh(context, thumb, [thumb, guid](UI::Context& live) { PaintThumb(live, thumb, guid); }, _owner);
				const auto replace = [terrain, index](const Guid& picked) {
					if (Terrain* live = TerrainById(terrain)) {
						ReplaceLayer(*live, index, picked);
					}
				};
				const str caption = LayerName(guid);
				ObjectField::Desc field;
				field.caption = caption;
				field.accepts = [](const UI::DragPayload& payload) { return TakesLayer(payload); };
				field.onDrop = [replace](const UI::DragPayload& payload, Vec2) {
					if (TakesLayer(payload)) {
						replace(payload.data.As<AssetDragData>().guid);
					}
				};
				field.pickTooltip = "Replace Layer";
				field.onPick = [contextPtr, replace, layers]() { OpenLayerChoices(*contextPtr, layers, replace); };
				field.resolveTarget = [guid]() -> EditorPingTarget { return {.asset = guid}; };
				const ObjectField::Parts parts = ObjectField::Build(context, row, field);
				UI::Style grow = context.GetStyle(parts.root);
				grow.flexGrow = 1.0f;
				context.SetStyle(parts.root, grow);
				const auto options = [contextPtr, terrain, index, count]() { OpenLayerOptions(*contextPtr, terrain, index, count); };
				EditorIcons::IconButton(context, row, EditorIcons::Glyph::More, "...", "Options for this layer", options);
				context.Events(row).onRightClick = options;
			}
			UI::ElementHandle addRow = Row(context, parent, "");
			UI::Widgets::ButtonDesc add;
			add.label = "Add Layer";
			add.font = UISystem::GetDefaultFont();
			add.fontSizePx = TextPx();
			add.onClick = [contextPtr, terrain]() { OpenAddLayerMenu(*contextPtr, contextPtr->GetPointerPosition(), terrain); };
			context.SetTooltip(UI::Widgets::Button(context, addRow, add), "Create a layer (or add a layer asset)");
			const std::function<void()> rebuild = PropertyDrawers::GetInspectorRebuilder();
			PropertyDrawers::SetRowRefresh(
				context, addRow,
				[terrain, layers, rebuild](UI::Context&) {
					Vector<Guid> listed{GetMemoryResource(MemTag::Editor)};
					const Terrain* live = TerrainById(terrain);
					if (const TerrainAsset* now = live ? live->GetAsset().Get() : nullptr) {
						ListLayers(*now, listed);
					}
					if (listed != layers) {
						rebuild();
					}
				},
				_owner);
		}

		constexpr std::string_view DetailGroup = "Edit Detail";

		using DetailFloat = f32 TerrainDetail::*;

		const TerrainDetail* DetailOf(u64 terrain, u32 index) {
			const Terrain* live = TerrainById(terrain);
			const TerrainAsset* asset = live ? live->GetAsset().Get() : nullptr;
			return asset && index < asset->details.size() && !asset->details[index].IsFree() ? &asset->details[index] : nullptr;
		}

		template <typename Change>
		void EditDetail(u64 terrain, u32 index, std::string_view field, Change change) {
			Terrain* live = TerrainById(terrain);
			const TerrainDetail* found = DetailOf(terrain, index);
			if (!live || !found) {
				return;
			}
			TerrainDetail value = *found;
			change(value);
			SetDetail(*live, index, value, field);
		}

		void BeginDetailEdit() {
			UndoSystem::BeginGroup(DetailGroup);
		}

		void EndDetailEdit() {
			if (UndoSystem::IsGroupOpen()) {
				UndoSystem::EndGroup();
			}
		}

		void Grow(UI::Context& context, UI::ElementHandle element) {
			UI::Style grow = context.GetStyle(element);
			grow.flexGrow = 1.0f;
			context.SetStyle(element, grow);
		}

		UI::ElementHandle DetailRow(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip) {
			UI::ElementHandle row = Row(context, parent, label);
			context.SetTooltip(row, tooltip);
			return row;
		}

		void DetailNumber(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip, u64 terrain, u32 index,
						  DetailFloat field, std::string_view name, f32 low, f32 high) {
			UI::ElementHandle row = DetailRow(context, parent, label, tooltip);
			const TerrainDetail* detail = DetailOf(terrain, index);
			UI::Widgets::NumberFieldDesc desc;
			desc.value = detail ? detail->*field : 0.0f;
			desc.minValue = low;
			desc.maxValue = high;
			desc.decimals = 2;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onChange = [terrain, index, field, name = str(name), low, high](f64 value) {
				EditDetail(terrain, index, name, [&](TerrainDetail& edited) { edited.*field = std::clamp(static_cast<f32>(value), low, high); });
			};
			desc.onScrubBegin = &BeginDetailEdit;
			desc.onScrubEnd = &EndDetailEdit;
			const UI::Widgets::NumberFieldParts parts = UI::Widgets::NumberField(context, row, desc);
			Grow(context, parts.root);
			PropertyDrawers::SetRowRefresh(
				context, row,
				[parts, terrain, index, field](UI::Context& live) {
					const TerrainDetail* now = DetailOf(terrain, index);
					if (now && live.IsAlive(parts.field) && live.GetFocused() != parts.field) {
						UI::Widgets::SetNumberFieldValue(live, parts, now->*field, 2);
					}
				},
				_owner);
		}

		void DetailSlider(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip, u64 terrain, u32 index,
						  DetailFloat field, std::string_view name) {
			UI::ElementHandle row = DetailRow(context, parent, label, tooltip);
			const TerrainDetail* detail = DetailOf(terrain, index);
			UI::Widgets::SliderDesc desc;
			desc.value = detail ? detail->*field : 0.0f;
			desc.showValueField = true;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onChange = [terrain, index, field, name = str(name)](f32 value) {
				EditDetail(terrain, index, name, [&](TerrainDetail& edited) { edited.*field = std::clamp(value, 0.0f, 1.0f); });
			};
			desc.onDragBegin = &BeginDetailEdit;
			desc.onDragEnd = &EndDetailEdit;
			const UI::Widgets::SliderParts parts = UI::Widgets::Slider(context, row, desc);
			Grow(context, parts.root);
			PropertyDrawers::SetRowRefresh(
				context, row,
				[parts, terrain, index, field](UI::Context& live) {
					if (const TerrainDetail* now = DetailOf(terrain, index)) {
						UI::Widgets::SetSliderValue(live, parts, 0.0f, 1.0f, now->*field);
					}
				},
				_owner);
		}

		void DetailColor(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip, u64 terrain, u32 index,
						 Color TerrainDetail::* field, std::string_view name) {
			UI::ElementHandle row = DetailRow(context, parent, label, tooltip);
			const TerrainDetail* detail = DetailOf(terrain, index);
			const UI::Widgets::ColorFieldParts parts = UI::Widgets::ColorSwatchField(
				context, row, detail ? detail->*field : Color::White(), UISystem::GetDefaultFont(), TextPx(),
				[terrain, index, field, name = str(name)](Color value) { EditDetail(terrain, index, name, [&](TerrainDetail& edited) { edited.*field = value; }); },
				&BeginDetailEdit, &EndDetailEdit);
			Grow(context, parts.root);
			PropertyDrawers::SetRowRefresh(
				context, row,
				[parts, terrain, index, field](UI::Context& live) {
					if (const TerrainDetail* now = DetailOf(terrain, index)) {
						UI::Widgets::SetColorSwatchFieldValue(live, parts, now->*field);
					}
				},
				_owner);
		}

		void DetailSeed(UI::Context& context, UI::ElementHandle parent, u64 terrain, u32 index) {
			UI::ElementHandle row = DetailRow(context, parent, "Seed", "Seed of the pattern of instances (change it for another pattern)");
			const TerrainDetail* detail = DetailOf(terrain, index);
			UI::Widgets::NumberFieldDesc desc;
			desc.value = detail ? static_cast<f64>(detail->seed) : 0.0;
			desc.minValue = 0.0;
			desc.maxValue = 4294967295.0;
			desc.decimals = 0;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onChange = [terrain, index](f64 value) {
				EditDetail(terrain, index, "seed", [&](TerrainDetail& edited) { edited.seed = static_cast<u32>(std::clamp(std::round(value), 0.0, 4294967295.0)); });
			};
			desc.onScrubBegin = &BeginDetailEdit;
			desc.onScrubEnd = &EndDetailEdit;
			const UI::Widgets::NumberFieldParts parts = UI::Widgets::NumberField(context, row, desc);
			Grow(context, parts.root);
			PropertyDrawers::SetRowRefresh(
				context, row,
				[parts, terrain, index](UI::Context& live) {
					const TerrainDetail* now = DetailOf(terrain, index);
					if (now && live.IsAlive(parts.field) && live.GetFocused() != parts.field) {
						UI::Widgets::SetNumberFieldValue(live, parts, static_cast<f64>(now->seed), 0);
					}
				},
				_owner);
		}

		void DetailShadows(UI::Context& context, UI::ElementHandle parent, u64 terrain, u32 index) {
			UI::ElementHandle row = DetailRow(context, parent, "Cast Shadows", "Instances of this detail cast shadows (off by default)");
			const TerrainDetail* detail = DetailOf(terrain, index);
			const UI::Widgets::CheckboxParts parts = UI::Widgets::Checkbox(context, row, detail && detail->castShadows, [terrain, index](bool value) {
				EditDetail(terrain, index, "castShadows", [&](TerrainDetail& edited) { edited.castShadows = value; });
			});
			PropertyDrawers::SetRowRefresh(
				context, row,
				[parts, terrain, index](UI::Context& live) {
					if (const TerrainDetail* now = DetailOf(terrain, index)) {
						UI::Widgets::SetCheckboxValue(live, parts, now->castShadows);
					}
				},
				_owner);
		}

		bool TakesDrawn(const UI::DragPayload& payload, TerrainDetailMode mode) {
			if (mode == TerrainDetailMode::Grass) {
				return ObjectField::TakesTexture(payload, RHI::TextureDimension::Texture2D);
			}
			return payload.type == "Asset"_hash && payload.data.Is<AssetDragData>() && StringHash{payload.data.As<AssetDragData>().assetTypeHash} == StringHash("MeshAsset");
		}

		void ReplaceDrawn(u64 terrain, u32 index, const Guid& picked) {
			Asset* loaded = picked.IsValid() ? AssetDatabase::LoadAssetByGuid(picked) : nullptr;
			const TerrainDetail* detail = DetailOf(terrain, index);
			if (!loaded || !detail) {
				return;
			}
			if (detail->mode == TerrainDetailMode::Grass && loaded->GetAssetTypeId() == StringHash("TextureAsset")) {
				EditDetail(terrain, index, "texture", [loaded](TerrainDetail& edited) { edited.texture = Handle<TextureAsset>(static_cast<TextureAsset*>(loaded)); });
			} else if (detail->mode == TerrainDetailMode::Mesh && loaded->GetAssetTypeId() == StringHash("MeshAsset")) {
				if (Terrain* live = TerrainById(terrain)) {
					SetDetailMesh(*live, index, Handle<MeshAsset>(static_cast<MeshAsset*>(loaded)));
				}
			}
		}

		bool TakesMaterial(const UI::DragPayload& payload) {
			return payload.type == "Asset"_hash && payload.data.Is<AssetDragData>() && StringHash{payload.data.As<AssetDragData>().assetTypeHash} == StringHash("MaterialAsset");
		}

		void ReplaceMaterial(u64 terrain, u32 index, const Guid& picked) {
			Asset* loaded = picked.IsValid() ? AssetDatabase::LoadAssetByGuid(picked) : nullptr;
			if (picked.IsValid() && (!loaded || loaded->GetAssetTypeId() != StringHash("MaterialAsset"))) {
				return;
			}
			const Handle<MaterialAsset> material = loaded ? Handle<MaterialAsset>(static_cast<MaterialAsset*>(loaded)) : Handle<MaterialAsset>{};
			EditDetail(terrain, index, "material", [material](TerrainDetail& edited) { edited.material = material; });
		}

		void OpenMaterialChoices(UI::Context& context, u64 terrain, u32 index) {
			Vector<AssetBrowserOps::AssignableAsset> found{GetMemoryResource(MemTag::Editor)};
			AssetBrowserOps::CollectAssignableAssets(StringHash("MaterialAsset"), found);
			Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
			for (const AssetBrowserOps::AssignableAsset& asset : found) {
				UI::Widgets::MenuItem item;
				item.label = asset.display;
				item.onSelect = [terrain, index, guid = asset.guid]() { ReplaceMaterial(terrain, index, guid); };
				items.push_back(std::move(item));
			}
			UI::Widgets::OpenMenu(context, context.GetPointerPosition(), {items.data(), items.size()}, UISystem::GetDefaultFont(), TextPx());
		}

		void DetailMaterial(UI::Context& context, UI::ElementHandle parent, u64 terrain, u32 index, const TerrainDetail& detail) {
			const bool mesh = detail.mode == TerrainDetailMode::Mesh;
			UI::ElementHandle row = DetailRow(context, parent, "Material",
											  mesh ? "Material of the mesh, tinted by the 2 colors (None for the built in look)"
												   : "Material for the texture above, tinted by the 2 colors (set its Alpha Clip for cut out blades, None for the built in look)");
			const Guid material = DetailMaterialAsset(detail);
			UI::Context* contextPtr = &context;
			const str caption = DetailMaterialName(detail);
			ObjectField::Desc field;
			field.caption = caption;
			field.accepts = &TakesMaterial;
			field.onDrop = [terrain, index](const UI::DragPayload& payload, Vec2) {
				if (TakesMaterial(payload)) {
					ReplaceMaterial(terrain, index, payload.data.As<AssetDragData>().guid);
				}
			};
			field.pickTooltip = "Select Material";
			field.onPick = [contextPtr, terrain, index]() { OpenMaterialChoices(*contextPtr, terrain, index); };
			if (material.IsValid()) {
				field.onClear = [terrain, index]() { ReplaceMaterial(terrain, index, Guid{}); };
			}
			field.resolveTarget = [material]() -> EditorPingTarget { return {.asset = material}; };
			Grow(context, ObjectField::Build(context, row, field).root);
		}

		void OpenDrawnChoices(UI::Context& context, u64 terrain, u32 index, TerrainDetailMode mode) {
			Vector<AssetBrowserOps::AssignableAsset> found{GetMemoryResource(MemTag::Editor)};
			AssetBrowserOps::CollectAssignableAssets(mode == TerrainDetailMode::Mesh ? StringHash("MeshAsset") : StringHash("TextureAsset"), found);
			Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
			for (const AssetBrowserOps::AssignableAsset& asset : found) {
				UI::Widgets::MenuItem item;
				item.label = asset.display;
				item.onSelect = [terrain, index, guid = asset.guid]() { ReplaceDrawn(terrain, index, guid); };
				items.push_back(std::move(item));
			}
			UI::Widgets::OpenMenu(context, context.GetPointerPosition(), {items.data(), items.size()}, UISystem::GetDefaultFont(), TextPx());
		}

		void DetailHeader(UI::Context& context, UI::ElementHandle parent, u64 terrain, u32 index, const TerrainDetail& detail) {
			UI::ElementHandle row = Row(context, parent, std::format("Detail {}", index + 1));
			const Guid drawn = DetailAsset(detail);
			UI::ElementHandle thumb = context.CreateElement();
			context.AppendChild(row, thumb);
			UI::Style thumbStyle;
			thumbStyle.width = UI::Length::Pixel(THUMB_PX);
			thumbStyle.height = UI::Length::Pixel(THUMB_PX);
			thumbStyle.flexShrink = 0.0f;
			thumbStyle.margin = {0.0f, 0.0f, 4.0f, 0.0f};
			thumbStyle.borderRadius = UI::Radii(EditorTheme::GetMetric(MetricToken::RadiusSm));
			context.SetStyle(thumb, thumbStyle);
			context.SetHoverable(thumb, false);
			PaintThumb(context, thumb, drawn);
			PropertyDrawers::SetRowRefresh(context, thumb, [thumb, drawn](UI::Context& live) { PaintThumb(live, thumb, drawn); }, _owner);
			const TerrainDetailMode mode = detail.mode;
			UI::Context* contextPtr = &context;
			const str caption = DetailName(detail);
			ObjectField::Desc field;
			field.caption = caption;
			field.accepts = [mode](const UI::DragPayload& payload) { return TakesDrawn(payload, mode); };
			field.onDrop = [terrain, index, mode](const UI::DragPayload& payload, Vec2) {
				if (TakesDrawn(payload, mode)) {
					ReplaceDrawn(terrain, index, payload.data.As<AssetDragData>().guid);
				}
			};
			field.pickTooltip = mode == TerrainDetailMode::Mesh ? "Replace Mesh" : "Replace Texture";
			field.onPick = [contextPtr, terrain, index, mode]() { OpenDrawnChoices(*contextPtr, terrain, index, mode); };
			field.resolveTarget = [drawn]() -> EditorPingTarget { return {.asset = drawn}; };
			const ObjectField::Parts parts = ObjectField::Build(context, row, field);
			Grow(context, parts.root);
			const auto options = [contextPtr, terrain, index]() {
				UI::Widgets::MenuItem items[1];
				items[0].label = "Remove Detail...";
				items[0].onSelect = [contextPtr, terrain, index]() { AskRemoveDetail(*contextPtr, terrain, index); };
				UI::Widgets::OpenMenu(*contextPtr, contextPtr->GetPointerPosition(), items, UISystem::GetDefaultFont(), TextPx());
			};
			EditorIcons::IconButton(context, row, EditorIcons::Glyph::More, "...", "Options for this detail", options);
			context.Events(row).onRightClick = options;
		}

		void ListDrawn(const TerrainAsset& asset, Vector<Guid>& out) {
			out.clear();
			for (const TerrainDetail& detail : asset.details) {
				out.push_back(detail.IsFree() ? Guid{} : DetailAsset(detail));
				out.push_back(detail.IsFree() ? Guid{} : DetailMaterialAsset(detail));
			}
		}

		void DetailRows(UI::Context& context, UI::ElementHandle parent, u64 terrain, const TerrainAsset& asset) {
			Vector<Guid> shown{GetMemoryResource(MemTag::Editor)};
			ListDrawn(asset, shown);
			u32 listed = 0;
			for (u32 index = 0; index < asset.details.size(); ++index) {
				const TerrainDetail& detail = asset.details[index];
				if (detail.IsFree()) {
					continue;
				}
				++listed;
				DetailHeader(context, parent, terrain, index, detail);
				DetailMaterial(context, parent, terrain, index, detail);
				DetailNumber(context, parent, "Density", "Instances per square meter where the painted density is full", terrain, index, &TerrainDetail::density, "density", 0.0f, 64.0f);
				DetailNumber(context, parent, "Min Width", "Narrowest instance in meters (a scale for a mesh)", terrain, index, &TerrainDetail::minWidth, "minWidth", 0.01f, 16.0f);
				DetailNumber(context, parent, "Max Width", "Widest instance in meters (a scale for a mesh)", terrain, index, &TerrainDetail::maxWidth, "maxWidth", 0.01f, 16.0f);
				DetailNumber(context, parent, "Min Height", "Shortest instance in meters (a scale for a mesh)", terrain, index, &TerrainDetail::minHeight, "minHeight", 0.01f, 16.0f);
				DetailNumber(context, parent, "Max Height", "Tallest instance in meters (a scale for a mesh)", terrain, index, &TerrainDetail::maxHeight, "maxHeight", 0.01f, 16.0f);
				DetailColor(context, parent, "Healthy Color", "Tint mixed with Dry Color by a noise of Noise Spread meters", terrain, index, &TerrainDetail::healthyColor, "healthyColor");
				DetailColor(context, parent, "Dry Color", "Tint mixed with Healthy Color by a noise of Noise Spread meters", terrain, index, &TerrainDetail::dryColor, "dryColor");
				DetailNumber(context, parent, "Noise Spread", "Size in meters of the noise mixing the 2 tints", terrain, index, &TerrainDetail::noiseSpread, "noiseSpread", 0.1f, 1000.0f);
				DetailSlider(context, parent, "Align To Ground", "0 to stand up, 1 to follow the ground's slope", terrain, index, &TerrainDetail::alignToGround, "alignToGround");
				DetailSeed(context, parent, terrain, index);
				DetailShadows(context, parent, terrain, index);
				DetailSlider(context, parent, "Bending", "Effect of wind on this detail (0-1)", terrain, index, &TerrainDetail::bending, "bending");
			}
			if (listed == 0) {
				ValueRow(context, parent, "Details", "None");
			}
			UI::Context* contextPtr = &context;
			UI::ElementHandle addRow = Row(context, parent, "");
			UI::Widgets::ButtonDesc add;
			add.label = "Add Detail";
			add.font = UISystem::GetDefaultFont();
			add.fontSizePx = TextPx();
			add.onClick = [contextPtr, terrain]() { OpenAddDetailMenu(*contextPtr, contextPtr->GetPointerPosition(), terrain); };
			context.SetTooltip(UI::Widgets::Button(context, addRow, add), "Add a grass texture or a detail mesh");
			const std::function<void()> rebuild = PropertyDrawers::GetInspectorRebuilder();
			PropertyDrawers::SetRowRefresh(
				context, addRow,
				[terrain, shown, rebuild](UI::Context&) {
					Vector<Guid> now{GetMemoryResource(MemTag::Editor)};
					const Terrain* live = TerrainById(terrain);
					if (const TerrainAsset* asset = live ? live->GetAsset().Get() : nullptr) {
						ListDrawn(*asset, now);
					}
					if (now != shown && rebuild) {
						rebuild();
					}
				},
				_owner);
		}

		void DrawDetails(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			DetailRows(context, parent, component.GetInstanceId(), *asset);
		}

		struct GridShape {
			f32 spacing = 0.0f;
			f32 heightBase = 0.0f;
			f32 heightStep = 0.0f;
			u32 tilePages = 0;
			u32 tiles = 0;

			bool operator==(const GridShape&) const = default;
		};

		GridShape ShapeOf(const TerrainAsset* asset) {
			return asset ? GridShape{asset->spacing, asset->heightBase, asset->heightStep, asset->tilePages, asset->GetTileCount()} : GridShape{};
		}

		void GridButton(UI::Context& context, UI::ElementHandle row, std::string_view label, std::string_view tooltip, std::function<void()> onClick) {
			UI::Widgets::ButtonDesc desc;
			desc.label = label;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onClick = std::move(onClick);
			UI::ElementHandle button = UI::Widgets::Button(context, row, desc);
			UI::Style style = context.GetStyle(button);
			style.margin = {0.0f, 0.0f, 6.0f, 0.0f};
			context.SetStyle(button, style);
			context.SetTooltip(button, tooltip);
		}

		void DrawGrid(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			GridRows(context, parent, *asset);
			const u64 id = component.GetInstanceId();
			UI::Context* contextPtr = &context;
			UI::ElementHandle buttons = Row(context, parent, "");
			GridButton(context, buttons, "Change Grid...", "Resample each tile to a new spacing, height range or tile resolution (cannot be undone)",
					   [contextPtr, id]() { OpenChangeGrid(*contextPtr, id); });
			GridButton(context, buttons, "Terrain Tiles", "Open the map of this terrain's tiles", [id]() { OpenTerrainTiles(id); });
			const GridShape shown = ShapeOf(asset);
			const std::function<void()> rebuild = PropertyDrawers::GetInspectorRebuilder();
			PropertyDrawers::SetRowRefresh(
				context, buttons,
				[id, shown, rebuild](UI::Context&) {
					const Terrain* live = TerrainById(id);
					if (ShapeOf(live ? live->GetAsset().Get() : nullptr) != shown && rebuild) {
						rebuild();
					}
				},
				_owner);
		}

		void DrawLayers(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			LayerRows(context, parent, component.GetInstanceId(), *asset);
		}

		str PagesText(Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			return terrain ? std::format("{} resident, {} wanted", terrain->GetResidentPageCount(), terrain->GetWantedPageCount()) : str();
		}

		str UnsavedText() {
			return std::format("{} of {}", TerrainTools::CountDirtyHotTiles(), GetSettings().unsavedTilesLimit);
		}

		void DrawStreaming(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			UI::ElementHandle pages = ValueRow(context, parent, "Pages", PagesText(component));
			PropertyDrawers::SetRowRefresh(
				context, pages,
				[pages, component](UI::Context& live) {
					const str text = PagesText(component);
					if (live.GetTextString(pages) != text) {
						live.SetTextString(pages, text);
					}
				},
				_owner);
			UI::ElementHandle unsaved = ValueRow(context, parent, "Unsaved Tiles", UnsavedText());
			PropertyDrawers::SetRowRefresh(
				context, unsaved,
				[unsaved](UI::Context& live) {
					const str text = UnsavedText();
					if (live.GetTextString(unsaved) != text) {
						live.SetTextString(unsaved, text);
					}
				},
				_owner);

			UI::ElementHandle row = Row(context, parent, "Debug View");
			Terrain* terrain = TerrainIn(component);
			UI::Widgets::DropdownDesc views;
			views.items = {DebugViews, std::size(DebugViews)};
			views.selected = terrain ? static_cast<u32>(TerrainImpl::TerrainAccess::GetDebugView(*terrain)) : 0;
			views.font = UISystem::GetDefaultFont();
			views.fontSizePx = TextPx();
			views.onSelect = [component](u32 index) {
				if (Terrain* live = TerrainIn(component); live && index < std::size(DebugViews)) {
					TerrainImpl::TerrainAccess::SetDebugView(*live, static_cast<TerrainImpl::TerrainDebugView>(index));
				}
			};
			UI::Widgets::Dropdown(context, row, views);
		}

		str NoteFor(Handle<Component> component) {
			const Component* live = component.Get();
			const SceneObject* owner = live ? live->GetOwner().Get() : nullptr;
			if (!owner) {
				return {};
			}
			constexpr f32 TOLERANCE = 1.0e-4f;
			const Quat rotation = owner->GetWorldRotation();
			const Vec3 scale = owner->GetLossyScale();
			const bool rotated = std::abs(rotation.w) < 1.0f - TOLERANCE;
			const bool scaled = std::abs(scale.x - 1.0f) > TOLERANCE || std::abs(scale.y - 1.0f) > TOLERANCE || std::abs(scale.z - 1.0f) > TOLERANCE;
			return rotated || scaled ? str(RotationNote) : str();
		}

		void DrawAssetGrid(UI::Context& context, UI::ElementHandle parent, const Guid&, Asset& asset) {
			GridRows(context, parent, static_cast<const TerrainAsset&>(asset));
		}

		void DrawAssetDetails(UI::Context& context, UI::ElementHandle parent, const Guid&, Asset& asset) {
			const auto& terrain = static_cast<const TerrainAsset&>(asset);
			u32 listed = 0;
			for (u32 index = 0; index < terrain.details.size(); ++index) {
				const TerrainDetail& detail = terrain.details[index];
				if (!detail.IsFree()) {
					ValueRow(context, parent, std::format("Detail {}", index + 1), DetailName(detail));
					++listed;
				}
			}
			if (listed == 0) {
				ValueRow(context, parent, "Details", "None");
			}
		}

		bool TakesPrefab(const UI::DragPayload& payload) {
			return payload.type == "Asset"_hash && payload.data.Is<AssetDragData>() && StringHash{payload.data.As<AssetDragData>().assetTypeHash} == StringHash("PrefabAsset");
		}

		void ReplacePrefab(u64 terrain, u32 index, const Guid& picked) {
			if (Terrain* found = TerrainById(terrain)) {
				SetTreePrefab(*found, index, picked);
			}
		}

		void OpenPrefabChoices(UI::Context& context, u64 terrain, u32 index) {
			Vector<AssetBrowserOps::AssignableAsset> found{GetMemoryResource(MemTag::Editor)};
			AssetBrowserOps::CollectAssignableAssets(StringHash("PrefabAsset"), found);
			Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
			for (const AssetBrowserOps::AssignableAsset& asset : found) {
				UI::Widgets::MenuItem item;
				item.label = asset.display;
				item.onSelect = [terrain, index, guid = asset.guid]() { ReplacePrefab(terrain, index, guid); };
				items.push_back(std::move(item));
			}
			UI::Widgets::OpenMenu(context, context.GetPointerPosition(), {items.data(), items.size()}, UISystem::GetDefaultFont(), TextPx());
		}

		void TreeRow(UI::Context& context, UI::ElementHandle parent, u64 terrain, u32 index, const TerrainTreeKind& kind) {
			UI::ElementHandle row = Row(context, parent, std::format("Tree {}", index + 1));
			const PrefabAsset* prefab = kind.prefab.Get();
			const Guid placed = prefab ? prefab->assetId : Guid{};
			UI::ElementHandle thumb = context.CreateElement();
			context.AppendChild(row, thumb);
			UI::Style thumbStyle;
			thumbStyle.width = UI::Length::Pixel(THUMB_PX);
			thumbStyle.height = UI::Length::Pixel(THUMB_PX);
			thumbStyle.flexShrink = 0.0f;
			thumbStyle.margin = {0.0f, 0.0f, 4.0f, 0.0f};
			thumbStyle.borderRadius = UI::Radii(EditorTheme::GetMetric(MetricToken::RadiusSm));
			context.SetStyle(thumb, thumbStyle);
			context.SetHoverable(thumb, false);
			PaintThumb(context, thumb, placed);
			PropertyDrawers::SetRowRefresh(context, thumb, [thumb, placed](UI::Context& live) { PaintThumb(live, thumb, placed); }, _owner);
			UI::Context* contextPtr = &context;
			const str caption = TreeName(kind);
			ObjectField::Desc field;
			field.caption = caption;
			field.accepts = [](const UI::DragPayload& payload) { return TakesPrefab(payload); };
			field.onDrop = [terrain, index](const UI::DragPayload& payload, Vec2) {
				if (TakesPrefab(payload)) {
					ReplacePrefab(terrain, index, payload.data.As<AssetDragData>().guid);
				}
			};
			field.pickTooltip = "Replace Prefab";
			field.onPick = [contextPtr, terrain, index]() { OpenPrefabChoices(*contextPtr, terrain, index); };
			field.resolveTarget = [placed]() -> EditorPingTarget { return {.asset = placed}; };
			const ObjectField::Parts parts = ObjectField::Build(context, row, field);
			Grow(context, parts.root);
			const auto options = [contextPtr, terrain, index]() {
				UI::Widgets::MenuItem items[1];
				items[0].label = "Remove Tree...";
				items[0].onSelect = [contextPtr, terrain, index]() { AskRemoveTree(*contextPtr, terrain, index); };
				UI::Widgets::OpenMenu(*contextPtr, contextPtr->GetPointerPosition(), items, UISystem::GetDefaultFont(), TextPx());
			};
			EditorIcons::IconButton(context, row, EditorIcons::Glyph::More, "...", "Options for this tree", options);
			context.Events(row).onRightClick = options;
		}

		void ListPlaced(const TerrainAsset& asset, Vector<Guid>& out) {
			out.clear();
			for (const TerrainTreeKind& kind : asset.trees) {
				const PrefabAsset* prefab = kind.prefab.Get();
				out.push_back(prefab ? prefab->assetId : Guid{});
			}
		}

		void TreeRows(UI::Context& context, UI::ElementHandle parent, u64 terrain, const TerrainAsset& asset) {
			Vector<Guid> shown{GetMemoryResource(MemTag::Editor)};
			ListPlaced(asset, shown);
			u32 listed = 0;
			for (u32 index = 0; index < asset.trees.size(); ++index) {
				if (!asset.trees[index].IsFree()) {
					TreeRow(context, parent, terrain, index, asset.trees[index]);
					++listed;
				}
			}
			if (listed == 0) {
				ValueRow(context, parent, "Trees", "None");
			}
			UI::Context* contextPtr = &context;
			UI::ElementHandle addRow = Row(context, parent, "");
			UI::Widgets::ButtonDesc add;
			add.label = "Add Tree";
			add.font = UISystem::GetDefaultFont();
			add.fontSizePx = TextPx();
			add.onClick = [contextPtr, terrain]() { OpenAddTreeMenu(*contextPtr, contextPtr->GetPointerPosition(), terrain); };
			context.SetTooltip(UI::Widgets::Button(context, addRow, add), "Add a prefab to place as a tree");
			const std::function<void()> rebuild = PropertyDrawers::GetInspectorRebuilder();
			PropertyDrawers::SetRowRefresh(
				context, addRow,
				[terrain, shown, rebuild](UI::Context&) {
					Vector<Guid> now{GetMemoryResource(MemTag::Editor)};
					const Terrain* live = TerrainById(terrain);
					if (const TerrainAsset* asset = live ? live->GetAsset().Get() : nullptr) {
						ListPlaced(*asset, now);
					}
					if (now != shown && rebuild) {
						rebuild();
					}
				},
				_owner);
		}

		void DrawTrees(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			TreeRows(context, parent, component.GetInstanceId(), *asset);
		}

		void DrawAssetTrees(UI::Context& context, UI::ElementHandle parent, const Guid&, Asset& asset) {
			const auto& terrain = static_cast<const TerrainAsset&>(asset);
			u32 listed = 0;
			for (u32 index = 0; index < terrain.trees.size(); ++index) {
				if (!terrain.trees[index].IsFree()) {
					ValueRow(context, parent, std::format("Tree {}", index + 1), TreeName(terrain.trees[index]));
					++listed;
				}
			}
			if (listed == 0) {
				ValueRow(context, parent, "Trees", "None");
			}
		}

		void DrawAssetLayers(UI::Context& context, UI::ElementHandle parent, const Guid&, Asset& asset) {
			Vector<Guid> layers{GetMemoryResource(MemTag::Editor)};
			ListLayers(static_cast<const TerrainAsset&>(asset), layers);
			if (layers.empty()) {
				ValueRow(context, parent, "Layers", "None");
			}
			for (u32 index = 0; index < layers.size(); ++index) {
				ValueRow(context, parent, std::format("Layer {}", index + 1), LayerName(layers[index]));
			}
		}

	} // anonymous namespace

	void RegisterInspector(const void* owner) {
		_owner = owner;
		const StringHash terrain = Terrain::GetReflectType()->name;
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Grid", 10, &DrawGrid}, owner);
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Layers", 20, &DrawLayers}, owner);
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Details", 25, &DrawDetails}, owner);
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Trees", 27, &DrawTrees}, owner);
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Streaming", 30, &DrawStreaming}, owner);
		PropertyDrawers::RegisterTransformNote(terrain, &NoteFor, owner);

		const StringHash asset = TerrainAsset::GetReflectType()->name;
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Grid", 10, {}, &DrawAssetGrid}, owner);
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Layers", 20, {}, &DrawAssetLayers}, owner);
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Details", 25, {}, &DrawAssetDetails}, owner);
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Trees", 27, {}, &DrawAssetTrees}, owner);
	}

} // namespace Shalltear::TerrainEditor
