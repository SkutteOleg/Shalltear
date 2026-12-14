#include "TerrainEditor.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"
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

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Edit/HotTiles.h"
#include "TerrainRuntime.h"
#include "Tiles/TerrainExchangeDialogs.h"
#include "Tiles/TerrainTilesPanel.h"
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
		PropertyDrawers::RegisterComponentInspectorSection(terrain, {"Streaming", 30, &DrawStreaming}, owner);
		PropertyDrawers::RegisterTransformNote(terrain, &NoteFor, owner);

		const StringHash asset = TerrainAsset::GetReflectType()->name;
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Grid", 10, {}, &DrawAssetGrid}, owner);
		PropertyDrawers::RegisterAssetInspectorSection(asset, {"Layers", 20, {}, &DrawAssetLayers}, owner);
	}

} // namespace Shalltear::TerrainEditor
