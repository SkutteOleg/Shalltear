#include "TerrainEditor.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/PropertyDrawers.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Edit/HotTiles.h"
#include "TerrainRuntime.h"
#include "Tools/TerrainEditing.h"

#include <algorithm>
#include <format>
#include <iterator>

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

		str LayerLabel(const Handle<TerrainLayer>& layer) {
			const TerrainLayer* live = layer.Get();
			if (!live) {
				return "Missing";
			}
			str file = Path(live->virtualPath).GetFilename();
			const size_t dot = file.find_last_of('.');
			return dot == str::npos ? file : file.substr(0, dot);
		}

		void LayerRows(UI::Context& context, UI::ElementHandle parent, const TerrainAsset& asset) {
			if (asset.layers.empty()) {
				ValueRow(context, parent, "Layers", "None");
				return;
			}
			for (size_t index = 0; index < asset.layers.size(); ++index) {
				ValueRow(context, parent, std::format("Layer {}", index + 1), LayerLabel(asset.layers[index]));
			}
		}

		void DrawGrid(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			GridRows(context, parent, *asset);
		}

		void DrawLayers(UI::Context& context, UI::ElementHandle parent, Handle<Component> component) {
			const Terrain* terrain = TerrainIn(component);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				ValueRow(context, parent, "Asset", "None");
				return;
			}
			LayerRows(context, parent, *asset);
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
	}

} // namespace Shalltear::TerrainEditor
