#include "TerrainEditor.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/EditorViewportOps.h"
#include "Shalltear/Editor/SceneViewTools.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Assets/TileAssetAccess.h"
#include "Brushes/TerrainBrush.h"
#include "Draw/Pools.h"
#include "Edit/TerrainCursor.h"
#include "Edit/TerrainStroke.h"
#include "TerrainRuntime.h"
#include "Tools/TerrainEditing.h"
#include "Tiles/TerrainTileOps.h"
#include "Tiles/TerrainTilesPanel.h"
#include "Tools/TerrainDetailOps.h"
#include "Tools/TerrainTreeOps.h"
#include "Tools/TerrainLayerOps.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>

namespace Shalltear::TerrainEditor {

	namespace {

		using SceneViewTools::PointerKind;

		constexpr std::string_view ToolName = "Terrain";

		constexpr f32 RAY_REACH = 1.0e6f;
		constexpr u32 RAISE_OR_LOWER = 0;
		constexpr u32 SET_HEIGHT = 1;
		constexpr u32 SMOOTH_HEIGHT = 2;
		constexpr u32 STAMP = 3;
		constexpr u32 PAINT_HOLES = 4;
		constexpr u32 PAINT_TEXTURE = 5;
		constexpr u32 PAINT_DETAILS = 6;
		constexpr u32 PAINT_TREES = 7;
		constexpr u32 TILES = 8;
		constexpr u32 NO_DETAIL = ~0u;
		constexpr u32 OUTLINE_SEGMENTS = 8;
		constexpr f64 NOTICE_SECONDS = 2.0;
		constexpr f64 FLASH_SECONDS = 0.6;
		constexpr u32 FLASH_SEGMENTS = 64;
		constexpr std::string_view Spaces[] = {"World", "Local"};
		constexpr u32 BRUSHES_PER_ROW = 6;
		constexpr f32 BRUSH_CELL_PX = 34.0f;
		constexpr f32 LABEL_PX = 84.0f;
		constexpr f32 SIZE_KEY_STEP = 1.1f;
		constexpr f32 OPACITY_KEY_STEP = 5.0f;
		constexpr f32 MIN_BRUSH_SIZE = 0.5f;
		constexpr f32 MAX_BRUSH_SIZE = 1024.0f;
		constexpr f32 PREVIEW_RADIUS = 64.0f;
		constexpr f32 PREVIEW_STRENGTH = 0.5f;
		constexpr std::string_view EngineBrushes[] = {"Soft Disc", "Medium Disc", "Hard Disc", "Noise", "Noise Large",
													  "Ridges", "Splat", "Cracks", "Stone"};

		struct ModeInfo {
			std::string_view name;
			std::string_view tooltip;
			EditorIcons::Icon icon;
			bool separatorBefore = false;
		};

		constexpr ModeInfo Modes[] = {
			{"Raise or Lower", "Raise the ground under the brush (Shift to lower)", EditorIcons::Glyph::TerrainRaiseLower, false},
			{"Set Height", "Move the ground toward a height (Shift+click to take the height under the cursor)", EditorIcons::Glyph::TerrainSetHeight, false},
			{"Smooth Height", "Even out the ground under the brush", EditorIcons::Glyph::TerrainSmoothHeight, false},
			{"Stamp", "Click to add the brush's shape to the ground", EditorIcons::Glyph::TerrainStamp, false},
			{"Paint Holes", "Paint holes in the ground (Shift to fill them)", EditorIcons::Glyph::TerrainPaintHoles, false},
			{"Paint Texture", "Paint the chosen layer (Shift+click to pick the layer under the cursor)", EditorIcons::Glyph::TerrainPaintTexture, true},
			{"Paint Details", "Paint the chosen detail (Shift to erase it, Ctrl to erase all details)", EditorIcons::Glyph::TerrainPaintDetails, false},
			{"Paint Trees", "Place the chosen tree (Shift to remove all trees, Ctrl to remove the chosen tree)", EditorIcons::Glyph::TerrainPaintTrees, false},
			{"Tiles", "Click an outlined cell to add a tile (Shift+click to remove one)", EditorIcons::Glyph::TerrainTiles, true},
		};

		struct ModeSettings {
			f32 TerrainEditorSettings::* size;
			f32 TerrainEditorSettings::* opacity;
			str TerrainEditorSettings::* brush;
			std::string_view sizeName;
			std::string_view opacityName;
			std::string_view brushName;
		};

		constexpr ModeSettings BrushModes[] = {
			{&TerrainEditorSettings::raiseLowerSize, &TerrainEditorSettings::raiseLowerOpacity, &TerrainEditorSettings::raiseLowerBrush, "raiseLowerSize", "raiseLowerOpacity", "raiseLowerBrush"},
			{&TerrainEditorSettings::setHeightSize, &TerrainEditorSettings::setHeightOpacity, &TerrainEditorSettings::setHeightBrush, "setHeightSize", "setHeightOpacity", "setHeightBrush"},
			{&TerrainEditorSettings::smoothHeightSize, &TerrainEditorSettings::smoothHeightOpacity, &TerrainEditorSettings::smoothHeightBrush, "smoothHeightSize", "smoothHeightOpacity", "smoothHeightBrush"},
			{&TerrainEditorSettings::stampSize, &TerrainEditorSettings::stampOpacity, &TerrainEditorSettings::stampBrush, "stampSize", "stampOpacity", "stampBrush"},
			{&TerrainEditorSettings::paintHolesSize, &TerrainEditorSettings::paintHolesOpacity, &TerrainEditorSettings::paintHolesBrush, "paintHolesSize", "paintHolesOpacity", "paintHolesBrush"},
			{&TerrainEditorSettings::paintTextureSize, &TerrainEditorSettings::paintTextureOpacity, &TerrainEditorSettings::paintTextureBrush, "paintTextureSize", "paintTextureOpacity", "paintTextureBrush"},
			{&TerrainEditorSettings::paintDetailsSize, &TerrainEditorSettings::paintDetailsOpacity, &TerrainEditorSettings::paintDetailsBrush, "paintDetailsSize", "paintDetailsOpacity", "paintDetailsBrush"},
			{&TerrainEditorSettings::paintTreesSize, &TerrainEditorSettings::paintTreesOpacity, &TerrainEditorSettings::paintTreesBrush, "paintTreesSize", "paintTreesOpacity", "paintTreesBrush"},
		};

		struct Stroking {
			std::unique_ptr<TerrainTools::TerrainStroke> stroke;
			std::string_view label;
			std::shared_ptr<TerrainTools::HotTileSet> hot;
			TerrainTools::EditorSource* source = nullptr;
			u64 terrain = 0;
		};

		struct BrushCell {
			Guid guid;
			UI::ElementHandle element;
			RHI::TextureHandle painted;
		};

		struct Panel {
			UI::Context* context = nullptr;
			Vector<BrushCell> brushes{GetMemoryResource(MemTag::Editor)};
			UI::Widgets::SliderParts size;
			UI::Widgets::SliderParts opacity;
			UI::Widgets::NumberFieldParts height;
			UI::Widgets::DropdownParts space;
			UI::Widgets::SliderParts blur;
			UI::Widgets::NumberFieldParts stampHeight;
			UI::Widgets::CheckboxParts subtract;
			UI::Widgets::SliderParts maxToAdd;
			UI::Widgets::CheckboxParts fill;
			UI::ElementHandle layers;
			Vector<Guid> builtLayers{GetMemoryResource(MemTag::Editor)};
			Vector<BrushCell> layerCells{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle details;
			Vector<Guid> builtDetails{GetMemoryResource(MemTag::Editor)};
			Vector<BrushCell> detailCells{GetMemoryResource(MemTag::Editor)};
			Vector<u32> detailKinds{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle trees;
			Vector<Guid> builtTrees{GetMemoryResource(MemTag::Editor)};
			Vector<BrushCell> treeCells{GetMemoryResource(MemTag::Editor)};
			Vector<u32> treeKinds{GetMemoryResource(MemTag::Editor)};
			UI::Widgets::SliderParts treeDensity;
			UI::Widgets::SliderParts treeHeight;
			UI::Widgets::SliderParts treeHeightRandom;
			UI::Widgets::CheckboxParts lockTreeWidth;
			UI::Widgets::SliderParts treeWidth;
			UI::Widgets::SliderParts treeWidthRandom;
			UI::Widgets::CheckboxParts randomTreeRotation;
			UI::Widgets::SliderParts treeColorVariation;
			u32 mode = 0;
			bool built = false;
		};

		struct ActiveTool {
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			u64 terrain = 0;
			Vec3 point{};
			f32 distance = 0.0f;
			u8 layer = NO_TERRAIN_LAYER;
			bool cursor = false;
			bool aimed = false;
			u8 level = 0;
			u32 mode = 0;
			Stroking stroking;
			LoadedBrush brush;
			Asset* brushAsset = nullptr;
			Guid brushId;
			bool brushLoaded = false;
			TextureAsset* preview = nullptr;
			Guid previewBrush;
			u64 shownOn = 0;
			bool asked = false;
			f64 noticeUntil = 0.0;
			f64 flashUntil = 0.0;
			TerrainImpl::PageKey flash;
			TerrainImpl::TileCoord cell{};
			bool cellAimed = false;
			bool cellFilled = false;
			bool shift = false;
			Vector<TerrainImpl::TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
			const TerrainAsset* listedAsset = nullptr;
			u64 listedLayout = 0;
			Panel panel;
		};

		ActiveTool* _active = nullptr;
		u64 _seed = 1;

		Terrain* TerrainOf(u64 instanceId) {
			Object* object = instanceId != 0 ? ObjectRegistry::Resolve(instanceId) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		const ModeSettings* SettingsOf(u32 mode) {
			return mode < std::size(BrushModes) ? &BrushModes[mode] : nullptr;
		}

		const ModeSettings& ActiveSettings() {
			const ModeSettings* mode = SettingsOf(_active ? _active->mode : RAISE_OR_LOWER);
			return mode ? *mode : BrushModes[RAISE_OR_LOWER];
		}

		f32 BrushSize() {
			return std::clamp(GetSettings().*ActiveSettings().size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE);
		}

		f32 BrushRadius() {
			return BrushSize() * 0.5f;
		}

		f32 Opacity() {
			return std::clamp(GetSettings().*ActiveSettings().opacity, 0.0f, 100.0f);
		}

		bool IsLocal() {
			return GetSettings().setHeightSpace == TerrainHeightSpace::Local;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
		}

		f32 TileSizeOf(const Terrain& terrain) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			return asset ? static_cast<f32>(TERRAIN_PAGE_CELLS * asset->tilePages) * asset->spacing : 0.0f;
		}

		str LayerName(const Terrain& terrain, u8 layer) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			const TerrainLayer* found = asset && layer < asset->layers.size() ? asset->layers[layer].Get() : nullptr;
			if (!found) {
				return {};
			}
			str file = Path(found->virtualPath).GetFilename();
			const size_t dot = file.find_last_of('.');
			return dot == str::npos ? file : file.substr(0, dot);
		}

		size_t BrushRank(const str& path) {
			for (size_t at = 0; at < std::size(EngineBrushes); ++at) {
				if (path == std::format("engine://Terrain/Brushes/{}.slterrainbrush", EngineBrushes[at])) {
					return at;
				}
			}
			return path.starts_with("engine://") ? std::size(EngineBrushes) : std::size(EngineBrushes) + 1;
		}

		void ListBrushes(Vector<Guid>& out) {
			out.clear();
			AssetDatabase::FindAssets(TerrainBrush::GetReflectType()->name, out);
			std::sort(out.begin(), out.end(), [](const Guid& a, const Guid& b) {
				const str pathA = AssetDatabase::LookupPath(a).ToString();
				const str pathB = AssetDatabase::LookupPath(b).ToString();
				const size_t rankA = BrushRank(pathA);
				const size_t rankB = BrushRank(pathB);
				return rankA != rankB ? rankA < rankB : pathA < pathB;
			});
		}

		Guid ChosenBrush() {
			const Guid chosen = Guid::FromString(GetSettings().*ActiveSettings().brush);
			Vector<Guid> brushes{GetMemoryResource(MemTag::Editor)};
			ListBrushes(brushes);
			if (std::find(brushes.begin(), brushes.end(), chosen) != brushes.end()) {
				return chosen;
			}
			return brushes.empty() ? Guid{} : brushes.front();
		}

		void ReleaseBrushAsset() {
			if (_active && _active->brushAsset) {
				AssetDatabase::UnloadAsset(_active->brushAsset);
				_active->brushAsset = nullptr;
			}
		}

		void EnsureBrush() {
			const Guid wanted = ChosenBrush();
			if (_active->brushLoaded && wanted == _active->brushId) {
				return;
			}
			ReleaseBrushAsset();
			Asset* asset = wanted.IsValid() ? AssetDatabase::LoadAssetByGuid(wanted) : nullptr;
			const bool isBrush = asset && TypeRegistry::IsDerivedFrom(asset->GetType(), TerrainBrush::GetReflectType());
			_active->brushAsset = asset;
			LoadBrush(isBrush ? static_cast<const TerrainBrush*>(asset) : nullptr, _active->brush);
			_active->brushId = wanted;
			_active->brushLoaded = true;
		}

		void DropPreview() {
			if (_active->preview) {
				_active->preview->NotifyUnloaded();
				Delete(_active->preview);
				_active->preview = nullptr;
			}
		}

		void MakePreview() {
			EnsureBrush();
			if (_active->preview && _active->previewBrush == _active->brushId) {
				return;
			}
			DropPreview();
			TerrainTools::Footprint print;
			TerrainTools::MakeFootprint(_active->brush.stroke.shape, PREVIEW_RADIUS, _active->brush.stroke.rotation, print);
			TextureAsset* texture = New<TextureAsset>(MemTag::Editor);
			texture->size = Vec2I(static_cast<i32>(print.width), static_cast<i32>(print.height));
			texture->format = RHI::Format::RGBA8Unorm;
			texture->storedMipLevels = 1;
			texture->settings.sRGB = false;
			texture->settings.generateMips = false;
			texture->settings.filter = TextureFilter::Bilinear;
			texture->settings.addressMode = RHI::AddressMode::ClampToEdge;
			texture->pixels.resize(print.values.size() * 4);
			for (size_t at = 0; at < print.values.size(); ++at) {
				const u8 value = static_cast<u8>(std::lround(std::clamp(print.values[at], 0.0f, 1.0f) * 255.0f));
				texture->pixels[at * 4] = value;
				texture->pixels[at * 4 + 1] = value;
				texture->pixels[at * 4 + 2] = value;
				texture->pixels[at * 4 + 3] = 255;
			}
			texture->NotifyLoaded();
			_active->preview = texture;
			_active->previewBrush = _active->brushId;
		}

		void SetPreview(Terrain& terrain, bool show) {
			TerrainImpl::TerrainRuntime* runtime = TerrainImpl::TerrainAccess::GetRuntime(terrain);
			TerrainImpl::TerrainPools* pools = runtime ? runtime->GetPools() : nullptr;
			if (!pools) {
				return;
			}
			TerrainImpl::BrushPreview brush;
			if (show) {
				const Color32 accent = EditorTheme::GetColor32(EditorTheme::ColorToken::Accent);
				brush.center = Vec2(_active->point.x, _active->point.z);
				brush.radius = BrushRadius();
				brush.mask = Handle<TextureAsset>(_active->preview);
				brush.tint = Color(accent.r / 255.0f, accent.g / 255.0f, accent.b / 255.0f, PREVIEW_STRENGTH);
			}
			pools->SetBrush(brush);
		}

		void ShowBrush() {
			Terrain* shown = _active->shownOn != 0 ? TerrainOf(_active->shownOn) : nullptr;
			Terrain* terrain = _active->cursor && SettingsOf(_active->mode) ? TerrainOf(_active->terrain) : nullptr;
			if (shown && shown != terrain) {
				SetPreview(*shown, false);
			}
			_active->shownOn = terrain ? terrain->GetInstanceId() : 0;
			if (terrain) {
				MakePreview();
				SetPreview(*terrain, true);
			}
		}

		void ChooseBrush(const Guid& guid) {
			if (TerrainEditorSettings* live = GetLiveSettings()) {
				live->*ActiveSettings().brush = guid.ToString();
				NoteSettingChanged(ActiveSettings().brushName);
			}
			if (_active) {
				_active->brushLoaded = false;
			}
		}

		void StepBrush(i32 step) {
			Vector<Guid> brushes{GetMemoryResource(MemTag::Editor)};
			ListBrushes(brushes);
			if (brushes.empty()) {
				return;
			}
			const auto at = std::find(brushes.begin(), brushes.end(), ChosenBrush());
			const i32 count = static_cast<i32>(brushes.size());
			const i32 index = at == brushes.end() ? 0 : static_cast<i32>(at - brushes.begin());
			ChooseBrush(brushes[static_cast<size_t>(((index + step) % count + count) % count)]);
		}

		void SetBrushSize(f32 size) {
			if (TerrainEditorSettings* live = GetLiveSettings()) {
				live->*ActiveSettings().size = std::clamp(size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE);
				NoteSettingChanged(ActiveSettings().sizeName);
			}
		}

		void SetOpacity(f32 opacity) {
			if (TerrainEditorSettings* live = GetLiveSettings()) {
				live->*ActiveSettings().opacity = std::clamp(opacity, 0.0f, 100.0f);
				NoteSettingChanged(ActiveSettings().opacityName);
			}
		}

		template <typename V>
		void SetModeValue(V TerrainEditorSettings::* field, std::string_view name, V value) {
			if (TerrainEditorSettings* live = GetLiveSettings()) {
				live->*field = value;
				NoteSettingChanged(name);
			}
		}

		u32 ChosenLayer(const Terrain& terrain) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			const u32 count = asset ? static_cast<u32>(asset->layers.size()) : 0u;
			return count == 0 ? 0u : std::min(GetSettings().paintTextureLayer, count - 1);
		}

		void ChooseLayer(u32 index) {
			SetModeValue(&TerrainEditorSettings::paintTextureLayer, "paintTextureLayer", index);
		}

		void StepLayer(i32 step) {
			const Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			const i32 count = asset ? static_cast<i32>(asset->layers.size()) : 0;
			if (count > 0) {
				ChooseLayer(static_cast<u32>((static_cast<i32>(ChosenLayer(*terrain)) + step % count + count) % count));
			}
		}

		u32 ChosenDetail(const Terrain& terrain) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			const u32 count = asset ? static_cast<u32>(asset->details.size()) : 0u;
			const u32 chosen = GetSettings().paintDetailsKind;
			if (chosen < count && !asset->details[chosen].IsFree()) {
				return chosen;
			}
			for (u32 index = 0; index < count; ++index) {
				if (!asset->details[index].IsFree()) {
					return index;
				}
			}
			return NO_DETAIL;
		}

		void ChooseDetail(u32 index) {
			SetModeValue(&TerrainEditorSettings::paintDetailsKind, "paintDetailsKind", index);
		}

		void StepDetail(i32 step) {
			const Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			const u32 chosen = terrain ? ChosenDetail(*terrain) : NO_DETAIL;
			if (!asset || chosen == NO_DETAIL) {
				return;
			}
			const i32 count = static_cast<i32>(asset->details.size());
			i32 index = static_cast<i32>(chosen);
			for (i32 tried = 0; tried < count; ++tried) {
				index = ((index + step) % count + count) % count;
				if (!asset->details[static_cast<size_t>(index)].IsFree()) {
					ChooseDetail(static_cast<u32>(index));
					return;
				}
			}
		}

		u32 ChosenTree(const Terrain& terrain) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			const u32 count = asset ? static_cast<u32>(asset->trees.size()) : 0u;
			const u32 chosen = GetSettings().paintTreesKind;
			if (chosen < count && !asset->trees[chosen].IsFree()) {
				return chosen;
			}
			for (u32 index = 0; index < count; ++index) {
				if (!asset->trees[index].IsFree()) {
					return index;
				}
			}
			return NO_DETAIL;
		}

		void ChooseTree(u32 index) {
			SetModeValue(&TerrainEditorSettings::paintTreesKind, "paintTreesKind", index);
		}

		void StepTree(i32 step) {
			const Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			const u32 chosen = terrain ? ChosenTree(*terrain) : NO_DETAIL;
			if (!asset || chosen == NO_DETAIL) {
				return;
			}
			const i32 count = static_cast<i32>(asset->trees.size());
			i32 index = static_cast<i32>(chosen);
			for (i32 tried = 0; tried < count; ++tried) {
				index = ((index + step) % count + count) % count;
				if (!asset->trees[static_cast<size_t>(index)].IsFree()) {
					ChooseTree(static_cast<u32>(index));
					return;
				}
			}
		}

		bool Aim(const Ray& ray) {
			_active->cursor = false;
			for (const Handle<Component>& target : _active->targets) {
				Terrain* terrain = TerrainOf(target.GetInstanceId());
				TerrainHit hit;
				if (!terrain || !terrain->Raycast(ray, RAY_REACH, hit) || (_active->cursor && hit.distance >= _active->distance)) {
					continue;
				}
				_active->cursor = true;
				_active->aimed = true;
				_active->terrain = terrain->GetInstanceId();
				_active->point = hit.point;
				_active->distance = hit.distance;
				_active->layer = hit.layer;
			}
			Terrain* terrain = _active->cursor ? TerrainOf(_active->terrain) : nullptr;
			if (!terrain) {
				_active->cursor = false;
				if (!_active->stroking.stroke) {
					SceneViewTools::SetStatus({});
				}
				ShowBrush();
				return false;
			}
			TerrainSample sample;
			_active->level = terrain->Sample(_active->point, sample) ? sample.level : std::numeric_limits<u8>::max();
			if (!_active->asked && Time::GetRealtimeSinceStartup() >= _active->noticeUntil) {
				SceneViewTools::SetStatus(TerrainTools::CursorStatus(_active->point, OriginOf(*terrain), TileSizeOf(*terrain), LayerName(*terrain, _active->layer)));
			}
			ShowBrush();
			return true;
		}

		bool OtherObjectInFront(const Ray& ray) {
			const Handle<SceneObject> picked = EditorViewportOps::PickObject(ray);
			if (!picked.IsValid()) {
				return false;
			}
			for (const Handle<Component>& target : _active->targets) {
				const Component* component = target.Get();
				if (component && component->GetOwner().GetInstanceId() == picked.GetInstanceId()) {
					return false;
				}
			}
			f32 enter = 0.0f;
			return EditorViewportOps::GetObjectWorldBounds(picked).Raycast(ray, enter) && enter < _active->distance;
		}

		bool TileBefore(const TerrainImpl::TileCoord& a, const TerrainImpl::TileCoord& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		const Vector<TerrainImpl::TileCoord>& ListedTiles(const TerrainAsset& asset) {
			const u64 layout = TerrainImpl::TerrainAssetAccess::GetLayoutRevision(asset);
			if (_active->listedAsset != &asset || _active->listedLayout != layout) {
				_active->tiles.clear();
				for (u32 index = 0; index < asset.GetTileCount(); ++index) {
					TerrainTileRef tile;
					if (asset.GetTile(index, tile)) {
						_active->tiles.push_back(TerrainImpl::TileCoord{tile.x, tile.z});
					}
				}
				std::sort(_active->tiles.begin(), _active->tiles.end(), TileBefore);
				_active->listedAsset = &asset;
				_active->listedLayout = layout;
			}
			return _active->tiles;
		}

		bool Listed(std::span<const TerrainImpl::TileCoord> tiles, i32 x, i32 z) {
			return std::binary_search(tiles.begin(), tiles.end(), TerrainImpl::TileCoord{x, z}, TileBefore);
		}

		bool NextToTile(std::span<const TerrainImpl::TileCoord> tiles, i32 x, i32 z) {
			return Listed(tiles, x - 1, z) || Listed(tiles, x + 1, z) || Listed(tiles, x, z - 1) || Listed(tiles, x, z + 1);
		}

		bool AimCell(const Ray& ray, bool shift) {
			_active->cellAimed = false;
			_active->shift = shift;
			Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			const f32 size = terrain ? TileSizeOf(*terrain) : 0.0f;
			if (!asset || !(size > 0.0f)) {
				SceneViewTools::SetStatus({});
				return false;
			}
			const Vec3 origin = OriginOf(*terrain);
			TerrainHit hit;
			Vec3 point;
			if (terrain->Raycast(ray, RAY_REACH, hit)) {
				point = hit.point;
			} else if (std::abs(ray.direction.y) > 1.0e-6f && (origin.y - ray.origin.y) / ray.direction.y > 0.0f) {
				point = ray.GetPoint((origin.y - ray.origin.y) / ray.direction.y);
			} else {
				SceneViewTools::SetStatus({});
				return false;
			}
			const TerrainImpl::TileCoord cell{TerrainTools::CursorTile(point.x - origin.x, size), TerrainTools::CursorTile(point.z - origin.z, size)};
			const Vector<TerrainImpl::TileCoord>& tiles = ListedTiles(*asset);
			_active->cell = cell;
			_active->cellFilled = Listed(tiles, cell.x, cell.z);
			_active->cellAimed = true;
			if (_active->cellFilled) {
				SceneViewTools::SetStatus(shift ? std::format("Click to remove the tile {}, {}", cell.x, cell.z)
												: std::format("Tile {}, {} (Shift+click to remove it)", cell.x, cell.z));
			} else if (NextToTile(tiles, cell.x, cell.z)) {
				SceneViewTools::SetStatus(std::format("Click to add the tile {}, {}", cell.x, cell.z));
			} else {
				SceneViewTools::SetStatus("Tiles are added next to a tile");
			}
			return true;
		}

		bool PressTiles(const SceneViewTools::PointerEvent& event) {
			if (!AimCell(event.ray, event.shift)) {
				return false;
			}
			Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset) {
				return false;
			}
			const Vector<TerrainImpl::TileCoord>& tiles = ListedTiles(*asset);
			const TerrainImpl::TileCoord cell = _active->cell;
			if (_active->cellFilled) {
				if (event.shift && _active->panel.context) {
					if (tiles.size() <= 1) {
						SceneViewTools::SetStatus("The last tile of a terrain can't be removed");
						_active->noticeUntil = Time::GetRealtimeSinceStartup() + NOTICE_SECONDS;
					} else {
						AskRemoveTiles(*_active->panel.context, terrain->GetInstanceId(), {&cell, 1});
					}
				}
				return true;
			}
			if (!NextToTile(tiles, cell.x, cell.z)) {
				return false;
			}
			const std::shared_ptr<TerrainTools::HotTileSet> hot = TerrainTools::FindHotTiles(asset->assetId);
			if (hot && IsTerrainTaskRunning(*hot)) {
				SceneViewTools::SetStatus("A terrain task is running (wait for it to end)");
				return true;
			}
			AddTiles(*terrain, {&cell, 1}, GetSettings().tilesFillFromNeighbors);
			return true;
		}

		Vec2 LocalPoint() {
			const Terrain* terrain = TerrainOf(_active->stroking.terrain);
			const Vec3 local = _active->point - (terrain ? OriginOf(*terrain) : Vec3{});
			return Vec2(local.x, local.z);
		}

		void AskToSave() {
			if (_active->asked) {
				return;
			}
			_active->asked = true;
			const u32 dirty = TerrainTools::CountDirtyHotTiles();
			SceneViewTools::SetStatus(std::format("{} terrain tiles have unsaved edits (the Unsaved Tiles Limit). Save them to edit more tiles", dirty));
			if (UI::Context* context = _active->panel.context) {
				EditorDialogs::OpenConfirm(*context, std::format("{} terrain tiles have unsaved edits (the Unsaved Tiles Limit). Save them now?", dirty), "Save", []() {
					TerrainTools::ForEachHotTileSet([](TerrainTools::HotTileSet& hot, void*) { SaveHotTiles(hot); }, nullptr);
				});
			}
		}

		void AfterDabs() {
			Stroking& stroking = _active->stroking;
			MarkHeatedDirty(*stroking.hot);
			if (stroking.stroke->HitLimit()) {
				AskToSave();
			}
			const Vector<TerrainImpl::PageKey> crowded = stroking.stroke->TakeCrowdedPages();
			if (!crowded.empty()) {
				const f64 now = Time::GetRealtimeSinceStartup();
				SceneViewTools::SetStatus(std::format("{} layers on this page (weakest dropped)", TerrainImpl::PALETTE_SIZE));
				_active->noticeUntil = now + NOTICE_SECONDS;
				_active->flashUntil = now + FLASH_SECONDS;
				_active->flash = crowded.back();
			}
		}

		void FinishStroke(bool cancel) {
			Stroking& stroking = _active->stroking;
			if (!stroking.stroke) {
				return;
			}
			if (cancel) {
				stroking.stroke->Cancel();
			} else {
				stroking.stroke->End();
				PushStroke(stroking.hot, std::move(stroking.stroke->GetUndo()), stroking.label);
			}
			MarkHeatedDirty(*stroking.hot);
			stroking = Stroking{};
			_active->asked = false;
		}

		TerrainTools::StrokeOperation OperationOf(u32 mode, bool shift, bool control) {
			switch (mode) {
			case SET_HEIGHT:
				return TerrainTools::StrokeOperation::SetHeight;
			case SMOOTH_HEIGHT:
				return TerrainTools::StrokeOperation::Smooth;
			case STAMP:
				return TerrainTools::StrokeOperation::Stamp;
			case PAINT_HOLES:
				return shift ? TerrainTools::StrokeOperation::FillHoles : TerrainTools::StrokeOperation::PaintHoles;
			case PAINT_TEXTURE:
				return TerrainTools::StrokeOperation::PaintLayer;
			case PAINT_TREES:
				return control ? TerrainTools::StrokeOperation::RemoveTreeKind
							   : (shift ? TerrainTools::StrokeOperation::RemoveTrees : TerrainTools::StrokeOperation::PlaceTrees);
			case PAINT_DETAILS:
				return control ? TerrainTools::StrokeOperation::EraseDetails
							   : (shift ? TerrainTools::StrokeOperation::EraseDetail : TerrainTools::StrokeOperation::PaintDetail);
			default:
				return shift ? TerrainTools::StrokeOperation::Lower : TerrainTools::StrokeOperation::Raise;
			}
		}

		TerrainTools::StrokeParams ParamsOf(const TerrainImpl::TerrainGrid& grid, const Terrain& terrain) {
			const TerrainEditorSettings& settings = GetSettings();
			TerrainTools::StrokeParams params;
			params.target = TerrainTools::TargetSteps(grid, settings.setHeightHeight, OriginOf(terrain).y, IsLocal());
			params.blurDirection = settings.smoothBlurDirection;
			params.stampHeight = settings.stampHeight / grid.heightStep;
			params.stampBase = TerrainTools::StepsOf(grid, 0.0f);
			params.maxToAdd = settings.stampMaxToAdd;
			params.subtract = settings.stampSubtract;
			params.layer = static_cast<u16>(ChosenLayer(terrain));
			const u32 detail = ChosenDetail(terrain);
			params.detail = static_cast<u16>(detail == NO_DETAIL ? 0u : detail);
			const u32 tree = ChosenTree(terrain);
			params.tree = static_cast<u16>(tree == NO_DETAIL ? 0u : tree);
			params.treeDensity = settings.treeDensity;
			params.treeHeight = settings.treeHeight;
			params.treeHeightRandom = settings.treeHeightRandom;
			params.treeWidth = settings.treeWidth;
			params.treeWidthRandom = settings.treeWidthRandom;
			params.treeColorVariation = settings.treeColorVariation;
			params.lockTreeWidth = settings.lockTreeWidth;
			params.randomTreeRotation = settings.randomTreeRotation;
			return params;
		}

		bool SampleHeight(Terrain& terrain, TerrainTools::EditorSource& source) {
			const Vec3 origin = OriginOf(terrain);
			f32 steps = 0.0f;
			if (!TerrainTools::HeightAt(source.GetReader(), Vec2(_active->point.x - origin.x, _active->point.z - origin.z), steps)) {
				return false;
			}
			const f32 local = TerrainTools::MetersOf(source.GetReader().GetGrid(), steps);
			SetModeValue(&TerrainEditorSettings::setHeightHeight, "setHeightHeight", IsLocal() ? local : local + origin.y);
			return true;
		}

		bool BeginStroke(const SceneViewTools::PointerEvent& event) {
			Terrain* terrain = TerrainOf(_active->terrain);
			TerrainTools::EditorSource* source = terrain ? FindEditorSource(*terrain) : nullptr;
			if (!source || !source->GetHotTiles()) {
				return false;
			}
			if (IsTerrainTaskRunning(*source->GetHotTiles())) {
				SceneViewTools::SetStatus("A terrain task is running (wait for it to end)");
				return false;
			}
			if (_active->mode == PAINT_TEXTURE) {
				const TerrainAsset* asset = terrain->GetAsset().Get();
				if (!asset || asset->layers.empty()) {
					SceneViewTools::SetStatus("Add a layer to paint (the + under Layers)");
					_active->noticeUntil = Time::GetRealtimeSinceStartup() + NOTICE_SECONDS;
					return false;
				}
				if (event.shift) {
					const Vec3 origin = OriginOf(*terrain);
					u16 layer = 0;
					if (TerrainTools::LayerAt(source->GetReader(), Vec2(_active->point.x - origin.x, _active->point.z - origin.z), layer) &&
						layer < asset->layers.size()) {
						ChooseLayer(layer);
					}
					return true;
				}
			}
			if (_active->mode == PAINT_DETAILS && !event.control && ChosenDetail(*terrain) == NO_DETAIL) {
				SceneViewTools::SetStatus("Add a detail to paint (the + under Details)");
				_active->noticeUntil = Time::GetRealtimeSinceStartup() + NOTICE_SECONDS;
				return false;
			}
			if (_active->mode == PAINT_TREES && (event.control || !event.shift) && ChosenTree(*terrain) == NO_DETAIL) {
				SceneViewTools::SetStatus("Add a tree to place (the + under Trees)");
				_active->noticeUntil = Time::GetRealtimeSinceStartup() + NOTICE_SECONDS;
				return false;
			}
			if (_active->mode == SET_HEIGHT && event.shift) {
				return SampleHeight(*terrain, *source);
			}
			EnsureBrush();
			TerrainTools::StrokeBrush brush = _active->brush.stroke;
			brush.radius = BrushRadius();
			brush.opacity = Opacity() / 100.0f;
			Stroking& stroking = _active->stroking;
			stroking.source = source;
			stroking.hot = source->GetHotTiles();
			stroking.terrain = terrain->GetInstanceId();
			stroking.label = Modes[_active->mode].name;
			stroking.stroke = std::make_unique<TerrainTools::TerrainStroke>(stroking.hot, source->GetReader(), OperationOf(_active->mode, event.shift, event.control), brush,
																			ParamsOf(source->GetReader().GetGrid(), *terrain), ++_seed);
			stroking.stroke->Begin(LocalPoint(), event.time);
			AfterDabs();
			return true;
		}

		bool Stroke(const SceneViewTools::PointerEvent& event) {
			Stroking& stroking = _active->stroking;
			if (!stroking.stroke) {
				return false;
			}
			if (!IsSourceLive(stroking.source)) {
				FinishStroke(false);
				return true;
			}
			if (_active->mode == RAISE_OR_LOWER || _active->mode == PAINT_HOLES || _active->mode == PAINT_DETAILS || _active->mode == PAINT_TREES) {
				stroking.stroke->SetOperation(OperationOf(_active->mode, event.shift, event.control));
			}
			if (Aim(event.ray) && _active->terrain == stroking.terrain) {
				stroking.stroke->MoveTo(LocalPoint(), event.time);
			} else {
				stroking.stroke->Hold(event.time);
			}
			AfterDabs();
			return true;
		}

		bool OnPointer(const SceneViewTools::PointerEvent& event) {
			if (!_active) {
				return false;
			}
			if (_active->mode == TILES) {
				switch (event.kind) {
				case PointerKind::Press:
					return PressTiles(event);
				case PointerKind::Hover:
				case PointerKind::Drag:
					AimCell(event.ray, event.shift);
					return true;
				default:
					break;
				}
			}
			switch (event.kind) {
			case PointerKind::Hover:
				Aim(event.ray);
				return true;
			case PointerKind::Drag:
				if (!Stroke(event)) {
					Aim(event.ray);
				}
				return true;
			case PointerKind::Press: {
				if (!Aim(event.ray) || OtherObjectInFront(event.ray)) {
					return false;
				}
				if (SettingsOf(_active->mode)) {
					BeginStroke(event);
				}
				return true;
			}
			case PointerKind::Release:
				FinishStroke(false);
				return true;
			case PointerKind::Cancel:
				FinishStroke(true);
				return true;
			case PointerKind::Leave:
				_active->cursor = false;
				_active->cellAimed = false;
				if (!_active->stroking.stroke) {
					SceneViewTools::SetStatus({});
				}
				ShowBrush();
				return true;
			}
			return false;
		}

		bool OnKey(Key key, bool shift, bool control) {
			if (!_active || control) {
				return false;
			}
			switch (key) {
			case Key::F:
				if (!_active->cursor || shift) {
					return false;
				}
				SceneViewTools::RequestFrame(TerrainTools::CursorFrameBounds(_active->point, BrushRadius()));
				return true;
			case Key::Comma:
			case Key::Period:
				if (shift) {
					if (_active->mode == PAINT_TEXTURE) {
						StepLayer(key == Key::Comma ? -1 : 1);
						return true;
					}
					if (_active->mode == PAINT_DETAILS) {
						StepDetail(key == Key::Comma ? -1 : 1);
						return true;
					}
					if (_active->mode == PAINT_TREES) {
						StepTree(key == Key::Comma ? -1 : 1);
						return true;
					}
					return false;
				}
				StepBrush(key == Key::Comma ? -1 : 1);
				return true;
			case Key::LeftBracket:
				SetBrushSize(BrushSize() / SIZE_KEY_STEP);
				return true;
			case Key::RightBracket:
				SetBrushSize(BrushSize() * SIZE_KEY_STEP);
				return true;
			case Key::Minus:
				SetOpacity(Opacity() - OPACITY_KEY_STEP);
				return true;
			case Key::Equal:
				SetOpacity(Opacity() + OPACITY_KEY_STEP);
				return true;
			default:
				return false;
			}
		}

		void HoldLayer(bool held) {
			for (const Handle<Component>& target : _active->targets) {
				if (Terrain* terrain = TerrainOf(target.GetInstanceId())) {
					TerrainImpl::TerrainAccess::SetHeldLayer(*terrain, held ? static_cast<u8>(std::min(ChosenLayer(*terrain), u32{254})) : TerrainImpl::NO_LAYER);
				}
			}
		}

		void OnTick(f32) {
			if (_active) {
				ShowBrush();
				HoldLayer(_active->mode == PAINT_TEXTURE);
			}
			Stroking* stroking = _active ? &_active->stroking : nullptr;
			if (!stroking || !stroking->stroke) {
				return;
			}
			if (!IsSourceLive(stroking->source)) {
				FinishStroke(false);
				return;
			}
			stroking->stroke->Hold(Time::GetRealtimeSinceStartup());
			AfterDabs();
		}

		f32 StampTop(const Terrain& terrain) {
			const TerrainEditorSettings& settings = GetSettings();
			const f32 shape = settings.stampHeight * Opacity() / 100.0f;
			const f32 ground = _active->point.y;
			const f32 base = OriginOf(terrain).y;
			const f32 added = settings.stampSubtract ? ground - shape : ground + shape;
			const f32 kept = settings.stampSubtract ? std::min(ground, base - shape) : std::max(ground, base + shape);
			return kept + (added - kept) * std::clamp(settings.stampMaxToAdd, 0.0f, 1.0f);
		}

		void DrawFlash(GizmoDrawContext& context) {
			const Terrain* terrain = _active ? TerrainOf(_active->terrain) : nullptr;
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset || !context.overlayLines || Time::GetRealtimeSinceStartup() >= _active->flashUntil) {
				return;
			}
			const Vec3 origin = OriginOf(*terrain);
			const f32 page = static_cast<f32>(TERRAIN_PAGE_CELLS) * asset->spacing;
			const f32 minX = origin.x + static_cast<f32>(_active->flash.x) * page;
			const f32 minZ = origin.z + static_cast<f32>(_active->flash.z) * page;
			TerrainTools::AppendGroundRect(
				*context.overlayLines, [terrain](f32 x, f32 z, f32& outHeight) { return terrain->SampleHeight(Vec3(x, 0.0f, z), outHeight); }, minX, minZ,
				minX + page, minZ + page, FLASH_SEGMENTS, EditorTheme::GetColor32(EditorTheme::ColorToken::StatusWarn));
		}

		void DrawTiles(GizmoDrawContext& context) {
			Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			const f32 size = terrain ? TileSizeOf(*terrain) : 0.0f;
			if (!asset || !(size > 0.0f) || !context.overlayLines) {
				return;
			}
			const Vec3 origin = OriginOf(*terrain);
			const Vector<TerrainImpl::TileCoord>& tiles = ListedTiles(*asset);
			const auto height = [terrain, origin](f32 x, f32 z, f32& outHeight) {
				if (!terrain->SampleHeight(Vec3(x, 0.0f, z), outHeight)) {
					outHeight = origin.y;
				}
				return true;
			};
			Vector<TerrainImpl::TileCoord> empty{GetMemoryResource(MemTag::Editor)};
			constexpr i32 Sides[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
			for (const TerrainImpl::TileCoord& tile : tiles) {
				for (const auto& side : Sides) {
					if (!Listed(tiles, tile.x + side[0], tile.z + side[1])) {
						empty.push_back(TerrainImpl::TileCoord{tile.x + side[0], tile.z + side[1]});
					}
				}
			}
			std::sort(empty.begin(), empty.end(), TileBefore);
			empty.erase(std::unique(empty.begin(), empty.end(), [](const TerrainImpl::TileCoord& a, const TerrainImpl::TileCoord& b) { return a.x == b.x && a.z == b.z; }),
						empty.end());
			const Color32 dim = EditorTheme::GetColor32(EditorTheme::ColorToken::TextDim);
			const Color32 accent = EditorTheme::GetColor32(EditorTheme::ColorToken::Accent);
			for (const TerrainImpl::TileCoord& cell : empty) {
				const bool hovered = _active->cellAimed && !_active->cellFilled && cell.x == _active->cell.x && cell.z == _active->cell.z;
				const f32 minX = origin.x + static_cast<f32>(cell.x) * size;
				const f32 minZ = origin.z + static_cast<f32>(cell.z) * size;
				TerrainTools::AppendGroundRect(*context.overlayLines, height, minX, minZ, minX + size, minZ + size, OUTLINE_SEGMENTS, hovered ? accent : dim);
			}
			if (_active->cellAimed && _active->cellFilled && _active->shift) {
				const f32 minX = origin.x + static_cast<f32>(_active->cell.x) * size;
				const f32 minZ = origin.z + static_cast<f32>(_active->cell.z) * size;
				TerrainTools::AppendGroundRect(*context.overlayLines, height, minX, minZ, minX + size, minZ + size, FLASH_SEGMENTS,
											   EditorTheme::GetColor32(EditorTheme::ColorToken::StatusWarn));
			}
		}

		void OnDraw(GizmoDrawContext& context) {
			if (_active && _active->mode == TILES) {
				DrawTiles(context);
				return;
			}
			DrawFlash(context);
			const Terrain* terrain = _active && _active->cursor ? TerrainOf(_active->terrain) : nullptr;
			if (!terrain || !context.overlayLines) {
				return;
			}
			const Color32 color = TerrainTools::CursorRingColor(EditorTheme::GetColor32(EditorTheme::ColorToken::Accent), _active->level);
			TerrainTools::AppendCursorRing(
				*context.overlayLines, [terrain](f32 x, f32 z, f32& outHeight) { return terrain->SampleHeight(Vec3(x, 0.0f, z), outHeight); },
				_active->point, BrushRadius(), color);
			if (_active->mode == STAMP && !_active->stroking.stroke) {
				const f32 top = StampTop(*terrain);
				TerrainTools::AppendCursorRing(
					*context.overlayLines,
					[top](f32, f32, f32& outHeight) {
						outHeight = top;
						return true;
					},
					_active->point, BrushRadius(), color);
			}
		}

		void OnActivate(std::span<const Handle<Component>> targets, u32 mode) {
			if (!_active) {
				_active = New<ActiveTool>(MemTag::Editor);
			}
			_active->targets.assign(targets.begin(), targets.end());
			_active->cursor = false;
			_active->mode = mode;
			if (!TerrainOf(_active->terrain) && !targets.empty()) {
				_active->terrain = targets.front().GetInstanceId();
			}
		}

		void OnSetMode(u32 mode) {
			if (_active) {
				FinishStroke(true);
				_active->mode = mode;
				_active->cellAimed = false;
				ShowBrush();
			}
		}

		void OnDeactivate() {
			if (!_active) {
				return;
			}
			FinishStroke(true);
			_active->cursor = false;
			HoldLayer(false);
			ShowBrush();
			DropPreview();
			ReleaseBrushAsset();
			Delete(_active);
			_active = nullptr;
		}

		UI::ElementHandle AddRow(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(parent, row);
			UI::Style style;
			style.flexDirection = UI::FlexDirection::Row;
			style.alignItems = UI::Align::Center;
			style.margin = {0.0f, 2.0f, 0.0f, 2.0f};
			context.SetStyle(row, style);
			UI::ElementHandle name = context.CreateElement();
			context.AppendChild(row, name);
			UI::Style nameStyle;
			nameStyle.width = UI::Length::Pixel(LABEL_PX);
			nameStyle.flexShrink = 0.0f;
			context.SetStyle(name, nameStyle);
			context.SetText(name, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), label);
			context.SetTooltip(name, tooltip);
			return row;
		}

		UI::Widgets::SliderParts AddSlider(UI::Context& context, UI::ElementHandle row, f32 minValue, f32 maxValue, f32 value, i32 decimals,
										   std::function<void(f32)> onChange) {
			UI::Widgets::SliderDesc desc;
			desc.minValue = minValue;
			desc.maxValue = maxValue;
			desc.value = value;
			desc.showValueField = true;
			desc.decimals = decimals;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
			desc.onChange = std::move(onChange);
			UI::Widgets::SliderParts parts = UI::Widgets::Slider(context, row, desc);
			UI::Style grow = context.GetStyle(parts.root);
			grow.flexGrow = 1.0f;
			context.SetStyle(parts.root, grow);
			return parts;
		}

		void PaintBrushCell(UI::Context& context, BrushCell& cell, bool chosen) {
			UI::Style style = context.GetStyle(cell.element);
			style.borderColor = chosen ? EditorTheme::GetColor(EditorTheme::ColorToken::Accent) : EditorTheme::GetColor(EditorTheme::ColorToken::EdgeBright);
			AssetPreviewEntry preview;
			if (EditorPreviewStore::Request(cell.guid, preview) && preview.texture.IsValid() && preview.texture != cell.painted) {
				style.background = UI::Brush::ImageBrush(preview.texture, preview.sampler);
				cell.painted = preview.texture;
			}
			context.SetStyle(cell.element, style);
		}

		void BuildBrushes(UI::Context& context, UI::ElementHandle body) {
			Vector<Guid> brushes{GetMemoryResource(MemTag::Editor)};
			ListBrushes(brushes);
			UI::ElementHandle title = context.CreateElement();
			context.AppendChild(body, title);
			context.SetText(title, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), "Brushes");
			context.SetTooltip(title, "Brush shapes (, and .)");
			UI::ElementHandle row;
			for (size_t at = 0; at < brushes.size(); ++at) {
				if (at % BRUSHES_PER_ROW == 0) {
					row = context.CreateElement();
					context.AppendChild(body, row);
					UI::Style rowStyle;
					rowStyle.flexDirection = UI::FlexDirection::Row;
					rowStyle.margin = {0.0f, 2.0f, 0.0f, 0.0f};
					context.SetStyle(row, rowStyle);
				}
				BrushCell cell;
				cell.guid = brushes[at];
				cell.element = context.CreateElement();
				context.AppendChild(row, cell.element);
				UI::Style style;
				style.width = UI::Length::Pixel(BRUSH_CELL_PX);
				style.height = UI::Length::Pixel(BRUSH_CELL_PX);
				style.margin = {0.0f, 0.0f, 3.0f, 0.0f};
				style.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
				style.borderRadius = UI::Radii(EditorTheme::GetMetric(EditorTheme::MetricToken::RadiusSm));
				context.SetStyle(cell.element, style);
				context.SetFocusable(cell.element, true);
				const str path = AssetDatabase::LookupPath(cell.guid).ToString();
				str name = Path(path).GetFilename();
				const size_t dot = name.find_last_of('.');
				context.SetTooltip(cell.element, dot == str::npos ? name : name.substr(0, dot));
				const Guid guid = cell.guid;
				UI::ElementEvents& events = context.Events(cell.element);
				events.onClick = [guid]() { ChooseBrush(guid); };
				events.onDoubleClick = [guid]() { EditorSelection::SelectAsset(guid); };
				_active->panel.brushes.push_back(cell);
			}
		}

		void BuildLayerCells(UI::Context& context) {
			Panel& panel = _active->panel;
			context.ClearChildren(panel.layers);
			panel.layerCells.clear();
			panel.builtLayers.clear();
			const Terrain* terrain = TerrainOf(_active->terrain);
			if (const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr) {
				ListLayers(*asset, panel.builtLayers);
			}
			const u64 terrainId = _active->terrain;
			UI::Context* contextPtr = &context;
			UI::ElementHandle row;
			for (size_t at = 0; at <= panel.builtLayers.size(); ++at) {
				if (at % BRUSHES_PER_ROW == 0) {
					row = context.CreateElement();
					context.AppendChild(panel.layers, row);
					UI::Style rowStyle;
					rowStyle.flexDirection = UI::FlexDirection::Row;
					rowStyle.margin = {0.0f, 2.0f, 0.0f, 0.0f};
					context.SetStyle(row, rowStyle);
				}
				BrushCell cell;
				cell.element = context.CreateElement();
				context.AppendChild(row, cell.element);
				UI::Style style;
				style.width = UI::Length::Pixel(BRUSH_CELL_PX);
				style.height = UI::Length::Pixel(BRUSH_CELL_PX);
				style.margin = {0.0f, 0.0f, 3.0f, 0.0f};
				style.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
				style.borderRadius = UI::Radii(EditorTheme::GetMetric(EditorTheme::MetricToken::RadiusSm));
				style.borderColor = EditorTheme::GetColor(EditorTheme::ColorToken::EdgeBright);
				style.alignItems = UI::Align::Center;
				style.justifyContent = UI::Align::Center;
				context.SetStyle(cell.element, style);
				context.SetFocusable(cell.element, true);
				UI::ElementEvents& events = context.Events(cell.element);
				if (at == panel.builtLayers.size()) {
					UI::ElementHandle plus = context.CreateElement();
					context.AppendChild(cell.element, plus);
					context.SetHoverable(plus, false);
					context.SetText(plus, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontHeading),
									EditorTheme::GetColor(EditorTheme::ColorToken::Text), "+");
					context.SetTooltip(cell.element, "Create a layer (or add a layer asset)");
					events.onClick = [contextPtr, terrainId]() { OpenAddLayerMenu(*contextPtr, contextPtr->GetPointerPosition(), terrainId); };
					continue;
				}
				cell.guid = panel.builtLayers[at];
				context.SetTooltip(cell.element, TerrainEditor::LayerName(cell.guid));
				const u32 index = static_cast<u32>(at);
				const Guid guid = cell.guid;
				events.onClick = [index]() { ChooseLayer(index); };
				events.onDoubleClick = [guid]() { EditorSelection::SelectAsset(guid); };
				panel.layerCells.push_back(cell);
			}
		}

		void BuildLayers(UI::Context& context, UI::ElementHandle body) {
			UI::ElementHandle title = context.CreateElement();
			context.AppendChild(body, title);
			context.SetText(title, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), "Layers");
			context.SetTooltip(title, "Layer to paint (Shift+, and Shift+., or Shift+click on the ground)");
			_active->panel.layers = context.CreateElement();
			context.AppendChild(body, _active->panel.layers);
			BuildLayerCells(context);
		}

		void RefreshLayers(UI::Context& context) {
			Panel& panel = _active->panel;
			if (!context.IsAlive(panel.layers)) {
				return;
			}
			const Terrain* terrain = TerrainOf(_active->terrain);
			Vector<Guid> listed{GetMemoryResource(MemTag::Editor)};
			if (const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr) {
				ListLayers(*asset, listed);
			}
			if (listed != panel.builtLayers) {
				BuildLayerCells(context);
			}
			const u32 chosen = terrain ? ChosenLayer(*terrain) : 0u;
			for (u32 at = 0; at < panel.layerCells.size(); ++at) {
				if (context.IsAlive(panel.layerCells[at].element)) {
					PaintBrushCell(context, panel.layerCells[at], at == chosen);
				}
			}
		}

		void ListDetailGuids(const TerrainAsset& asset, Vector<Guid>& out) {
			out.clear();
			for (const TerrainDetail& detail : asset.details) {
				out.push_back(detail.IsFree() ? Guid{} : DetailAsset(detail));
			}
		}

		void BuildDetailCells(UI::Context& context) {
			Panel& panel = _active->panel;
			context.ClearChildren(panel.details);
			panel.detailCells.clear();
			panel.detailKinds.clear();
			panel.builtDetails.clear();
			const Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (asset) {
				ListDetailGuids(*asset, panel.builtDetails);
			}
			const u64 terrainId = _active->terrain;
			UI::Context* contextPtr = &context;
			UI::ElementHandle row;
			u32 placed = 0;
			for (size_t at = 0; at <= panel.builtDetails.size(); ++at) {
				const bool add = at == panel.builtDetails.size();
				if (!add && asset->details[at].IsFree()) {
					continue;
				}
				if (placed++ % BRUSHES_PER_ROW == 0) {
					row = context.CreateElement();
					context.AppendChild(panel.details, row);
					UI::Style rowStyle;
					rowStyle.flexDirection = UI::FlexDirection::Row;
					rowStyle.margin = {0.0f, 2.0f, 0.0f, 0.0f};
					context.SetStyle(row, rowStyle);
				}
				BrushCell cell;
				cell.element = context.CreateElement();
				context.AppendChild(row, cell.element);
				UI::Style style;
				style.width = UI::Length::Pixel(BRUSH_CELL_PX);
				style.height = UI::Length::Pixel(BRUSH_CELL_PX);
				style.margin = {0.0f, 0.0f, 3.0f, 0.0f};
				style.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
				style.borderRadius = UI::Radii(EditorTheme::GetMetric(EditorTheme::MetricToken::RadiusSm));
				style.borderColor = EditorTheme::GetColor(EditorTheme::ColorToken::EdgeBright);
				style.alignItems = UI::Align::Center;
				style.justifyContent = UI::Align::Center;
				context.SetStyle(cell.element, style);
				context.SetFocusable(cell.element, true);
				UI::ElementEvents& events = context.Events(cell.element);
				if (add) {
					UI::ElementHandle plus = context.CreateElement();
					context.AppendChild(cell.element, plus);
					context.SetHoverable(plus, false);
					context.SetText(plus, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontHeading),
									EditorTheme::GetColor(EditorTheme::ColorToken::Text), "+");
					context.SetTooltip(cell.element, "Add a grass texture or a detail mesh");
					events.onClick = [contextPtr, terrainId]() { OpenAddDetailMenu(*contextPtr, contextPtr->GetPointerPosition(), terrainId); };
					continue;
				}
				cell.guid = panel.builtDetails[at];
				context.SetTooltip(cell.element, DetailName(asset->details[at]));
				const u32 index = static_cast<u32>(at);
				const Guid guid = cell.guid;
				events.onClick = [index]() { ChooseDetail(index); };
				events.onDoubleClick = [guid]() { EditorSelection::SelectAsset(guid); };
				panel.detailCells.push_back(cell);
				panel.detailKinds.push_back(index);
			}
		}

		void BuildDetails(UI::Context& context, UI::ElementHandle body) {
			UI::ElementHandle title = context.CreateElement();
			context.AppendChild(body, title);
			context.SetText(title, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), "Details");
			context.SetTooltip(title, "Detail to paint (Shift+, and Shift+.), with its fields in the Inspector");
			_active->panel.details = context.CreateElement();
			context.AppendChild(body, _active->panel.details);
			BuildDetailCells(context);
		}

		void RefreshDetails(UI::Context& context) {
			Panel& panel = _active->panel;
			if (!context.IsAlive(panel.details)) {
				return;
			}
			const Terrain* terrain = TerrainOf(_active->terrain);
			Vector<Guid> listed{GetMemoryResource(MemTag::Editor)};
			if (const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr) {
				ListDetailGuids(*asset, listed);
			}
			if (listed != panel.builtDetails) {
				BuildDetailCells(context);
			}
			const u32 chosen = terrain ? ChosenDetail(*terrain) : NO_DETAIL;
			for (size_t at = 0; at < panel.detailCells.size(); ++at) {
				if (context.IsAlive(panel.detailCells[at].element)) {
					PaintBrushCell(context, panel.detailCells[at], panel.detailKinds[at] == chosen);
				}
			}
		}

		void ListTreeGuids(const TerrainAsset& asset, Vector<Guid>& out) {
			out.clear();
			for (const TerrainTreeKind& kind : asset.trees) {
				const PrefabAsset* prefab = kind.prefab.Get();
				out.push_back(prefab ? prefab->assetId : Guid{});
			}
		}

		void BuildTreeCells(UI::Context& context) {
			Panel& panel = _active->panel;
			context.ClearChildren(panel.trees);
			panel.treeCells.clear();
			panel.treeKinds.clear();
			panel.builtTrees.clear();
			const Terrain* terrain = TerrainOf(_active->terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (asset) {
				ListTreeGuids(*asset, panel.builtTrees);
			}
			const u64 terrainId = _active->terrain;
			UI::Context* contextPtr = &context;
			UI::ElementHandle row;
			u32 placed = 0;
			for (size_t at = 0; at <= panel.builtTrees.size(); ++at) {
				const bool add = at == panel.builtTrees.size();
				if (!add && asset->trees[at].IsFree()) {
					continue;
				}
				if (placed++ % BRUSHES_PER_ROW == 0) {
					row = context.CreateElement();
					context.AppendChild(panel.trees, row);
					UI::Style rowStyle;
					rowStyle.flexDirection = UI::FlexDirection::Row;
					rowStyle.margin = {0.0f, 2.0f, 0.0f, 0.0f};
					context.SetStyle(row, rowStyle);
				}
				BrushCell cell;
				cell.element = context.CreateElement();
				context.AppendChild(row, cell.element);
				UI::Style style;
				style.width = UI::Length::Pixel(BRUSH_CELL_PX);
				style.height = UI::Length::Pixel(BRUSH_CELL_PX);
				style.margin = {0.0f, 0.0f, 3.0f, 0.0f};
				style.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
				style.borderRadius = UI::Radii(EditorTheme::GetMetric(EditorTheme::MetricToken::RadiusSm));
				style.borderColor = EditorTheme::GetColor(EditorTheme::ColorToken::EdgeBright);
				style.alignItems = UI::Align::Center;
				style.justifyContent = UI::Align::Center;
				context.SetStyle(cell.element, style);
				context.SetFocusable(cell.element, true);
				UI::ElementEvents& events = context.Events(cell.element);
				if (add) {
					UI::ElementHandle plus = context.CreateElement();
					context.AppendChild(cell.element, plus);
					context.SetHoverable(plus, false);
					context.SetText(plus, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontHeading),
									EditorTheme::GetColor(EditorTheme::ColorToken::Text), "+");
					context.SetTooltip(cell.element, "Add Tree... (a prefab to place)");
					events.onClick = [contextPtr, terrainId]() { OpenAddTreeMenu(*contextPtr, contextPtr->GetPointerPosition(), terrainId); };
					continue;
				}
				cell.guid = panel.builtTrees[at];
				context.SetTooltip(cell.element, TreeName(asset->trees[at]));
				const u32 index = static_cast<u32>(at);
				const Guid guid = cell.guid;
				events.onClick = [index]() { ChooseTree(index); };
				events.onDoubleClick = [guid]() { EditorSelection::SelectAsset(guid); };
				panel.treeCells.push_back(cell);
				panel.treeKinds.push_back(index);
			}
		}

		void BuildTrees(UI::Context& context, UI::ElementHandle body) {
			UI::ElementHandle title = context.CreateElement();
			context.AppendChild(body, title);
			context.SetText(title, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), "Trees");
			context.SetTooltip(title, "Tree to place (Shift+, and Shift+.), with its prefab in the Inspector");
			_active->panel.trees = context.CreateElement();
			context.AppendChild(body, _active->panel.trees);
			BuildTreeCells(context);
		}

		void RefreshTrees(UI::Context& context) {
			Panel& panel = _active->panel;
			if (!context.IsAlive(panel.trees)) {
				return;
			}
			const Terrain* terrain = TerrainOf(_active->terrain);
			Vector<Guid> listed{GetMemoryResource(MemTag::Editor)};
			if (const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr) {
				ListTreeGuids(*asset, listed);
			}
			if (listed != panel.builtTrees) {
				BuildTreeCells(context);
			}
			const u32 chosen = terrain ? ChosenTree(*terrain) : NO_DETAIL;
			for (size_t at = 0; at < panel.treeCells.size(); ++at) {
				if (context.IsAlive(panel.treeCells[at].element)) {
					PaintBrushCell(context, panel.treeCells[at], panel.treeKinds[at] == chosen);
				}
			}
		}

		void FlattenTile() {
			Terrain* terrain = _active ? TerrainOf(_active->terrain) : nullptr;
			TerrainTools::EditorSource* source = terrain ? FindEditorSource(*terrain) : nullptr;
			const f32 size = terrain ? TileSizeOf(*terrain) : 0.0f;
			if (!source || !source->GetHotTiles() || !(size > 0.0f) || IsTerrainTaskRunning(*source->GetHotTiles())) {
				return;
			}
			if (!_active->aimed) {
				SceneViewTools::SetStatus("Point at a tile -> Flatten Tile");
				return;
			}
			const Vec3 local = _active->point - OriginOf(*terrain);
			const i32 tileX = static_cast<i32>(std::floor(local.x / size));
			const i32 tileZ = static_cast<i32>(std::floor(local.z / size));
			const TerrainImpl::TerrainGrid& grid = source->GetReader().GetGrid();
			TerrainTools::TerrainStroke stroke(source->GetHotTiles(), source->GetReader(), TerrainTools::StrokeOperation::SetHeight, TerrainTools::StrokeBrush{});
			if (stroke.FillTile(tileX, tileZ, TerrainTools::TargetSteps(grid, GetSettings().setHeightHeight, OriginOf(*terrain).y, IsLocal()))) {
				PushStroke(source->GetHotTiles(), std::move(stroke.GetUndo()), "Flatten Tile");
				MarkHeatedDirty(*source->GetHotTiles());
			} else if (stroke.HitLimit()) {
				AskToSave();
			}
		}

		void AskFlattenAll(UI::Context& context) {
			Terrain* terrain = _active ? TerrainOf(_active->terrain) : nullptr;
			if (!terrain) {
				return;
			}
			const u64 id = terrain->GetInstanceId();
			const f32 height = GetSettings().setHeightHeight;
			EditorDialogs::OpenConfirm(context, std::format("Flatten each tile of this terrain to {:.2f} m ({})?", height, Spaces[IsLocal() ? 1 : 0]),
									   "Flatten All (cannot be undone)", [id, height]() {
										   Terrain* found = TerrainOf(id);
										   TerrainTools::EditorSource* source = found ? FindEditorSource(*found) : nullptr;
										   if (!source) {
											   return;
										   }
										   const f32 steps = TerrainTools::TargetSteps(source->GetReader().GetGrid(), height, OriginOf(*found).y, IsLocal());
										   StartFlattenAll(*source, static_cast<u16>(std::lround(std::clamp(steps, 0.0f, 65535.0f))));
									   });
		}

		UI::Widgets::NumberFieldParts AddNumber(UI::Context& context, UI::ElementHandle row, f64 value, std::function<void(f64)> onChange) {
			UI::Widgets::NumberFieldDesc desc;
			desc.value = value;
			desc.decimals = 2;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
			desc.onChange = std::move(onChange);
			UI::Widgets::NumberFieldParts parts = UI::Widgets::NumberField(context, row, desc);
			UI::Style grow = context.GetStyle(parts.root);
			grow.flexGrow = 1.0f;
			context.SetStyle(parts.root, grow);
			return parts;
		}

		void AddButton(UI::Context& context, UI::ElementHandle row, std::string_view label, std::string_view tooltip, std::function<void()> onClick) {
			UI::Widgets::ButtonDesc desc;
			desc.label = label;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
			desc.onClick = std::move(onClick);
			UI::ElementHandle button = UI::Widgets::Button(context, row, desc);
			context.SetTooltip(button, tooltip);
		}

		void BuildModeRows(UI::Context& context, UI::ElementHandle body, u32 mode) {
			const TerrainEditorSettings& settings = GetSettings();
			Panel& panel = _active->panel;
			if (mode == SET_HEIGHT) {
				UI::ElementHandle heightRow = AddRow(context, body, "Height", "Height to move the ground toward (Shift+click to sample it)");
				panel.height = AddNumber(context, heightRow, settings.setHeightHeight,
										 [](f64 value) { SetModeValue(&TerrainEditorSettings::setHeightHeight, "setHeightHeight", static_cast<f32>(value)); });
				UI::ElementHandle spaceRow = AddRow(context, body, "Space", "World height, or Local (over the terrain object's height)");
				UI::Widgets::DropdownDesc space;
				space.items = Spaces;
				space.selected = IsLocal() ? 1u : 0u;
				space.font = UISystem::GetDefaultFont();
				space.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
				space.onSelect = [](u32 index) {
					SetModeValue(&TerrainEditorSettings::setHeightSpace, "setHeightSpace", index == 1 ? TerrainHeightSpace::Local : TerrainHeightSpace::World);
				};
				panel.space = UI::Widgets::Dropdown(context, spaceRow, space);
				UI::ElementHandle buttons = AddRow(context, body, "", "");
				AddButton(context, buttons, "Flatten Tile", "Set the tile under the cursor to Height", []() { FlattenTile(); });
				UI::Context* contextPtr = &context;
				AddButton(context, buttons, "Flatten All", "Set each tile of the terrain to Height (cannot be undone)", [contextPtr]() { AskFlattenAll(*contextPtr); });
			} else if (mode == SMOOTH_HEIGHT) {
				UI::ElementHandle blurRow = AddRow(context, body, "Blur Direction", "-1 to lower peaks only, 1 to fill pits only, 0 for both");
				panel.blur = AddSlider(context, blurRow, -1.0f, 1.0f, settings.smoothBlurDirection, 2,
									   [](f32 value) { SetModeValue(&TerrainEditorSettings::smoothBlurDirection, "smoothBlurDirection", value); });
			} else if (mode == STAMP) {
				UI::ElementHandle heightRow = AddRow(context, body, "Stamp Height", "Height of the stamp in meters at Opacity 100");
				panel.stampHeight = AddNumber(context, heightRow, settings.stampHeight,
											  [](f64 value) { SetModeValue(&TerrainEditorSettings::stampHeight, "stampHeight", static_cast<f32>(value)); });
				UI::ElementHandle subtractRow = AddRow(context, body, "Subtract", "Lower the ground (not raise it)");
				panel.subtract = UI::Widgets::Checkbox(context, subtractRow, settings.stampSubtract,
													   [](bool value) { SetModeValue(&TerrainEditorSettings::stampSubtract, "stampSubtract", value); });
				UI::ElementHandle mixRow = AddRow(context, body, "Max to Add", "0 to keep the higher of ground and stamp, 1 to add them");
				panel.maxToAdd = AddSlider(context, mixRow, 0.0f, 1.0f, settings.stampMaxToAdd, 2,
										   [](f32 value) { SetModeValue(&TerrainEditorSettings::stampMaxToAdd, "stampMaxToAdd", value); });
			} else if (mode == PAINT_TREES) {
				UI::ElementHandle densityRow = AddRow(context, body, "Tree Density", "Trees per 100 square meters under the brush at Opacity 100");
				panel.treeDensity = AddSlider(context, densityRow, 0.1f, 100.0f, settings.treeDensity, 1,
											  [](f32 value) { SetModeValue(&TerrainEditorSettings::treeDensity, "treeDensity", value); });
				UI::ElementHandle heightRow = AddRow(context, body, "Tree Height", "Height scale of a placed tree");
				panel.treeHeight = AddSlider(context, heightRow, 0.25f, 3.9f, settings.treeHeight, 2,
											 [](f32 value) { SetModeValue(&TerrainEditorSettings::treeHeight, "treeHeight", value); });
				UI::ElementHandle heightRandomRow = AddRow(context, body, "Height Random", "Relative range around Tree Height");
				panel.treeHeightRandom = AddSlider(context, heightRandomRow, 0.0f, 1.0f, settings.treeHeightRandom, 2,
												   [](f32 value) { SetModeValue(&TerrainEditorSettings::treeHeightRandom, "treeHeightRandom", value); });
				UI::ElementHandle lockRow = AddRow(context, body, "Lock Width To Height", "Width scale the same as height scale");
				panel.lockTreeWidth = UI::Widgets::Checkbox(context, lockRow, settings.lockTreeWidth,
															[](bool value) { SetModeValue(&TerrainEditorSettings::lockTreeWidth, "lockTreeWidth", value); });
				UI::ElementHandle widthRow = AddRow(context, body, "Tree Width", "Width scale of a placed tree");
				panel.treeWidth = AddSlider(context, widthRow, 0.25f, 3.9f, settings.treeWidth, 2,
											[](f32 value) { SetModeValue(&TerrainEditorSettings::treeWidth, "treeWidth", value); });
				UI::ElementHandle widthRandomRow = AddRow(context, body, "Width Random", "Relative range around Tree Width");
				panel.treeWidthRandom = AddSlider(context, widthRandomRow, 0.0f, 1.0f, settings.treeWidthRandom, 2,
												  [](f32 value) { SetModeValue(&TerrainEditorSettings::treeWidthRandom, "treeWidthRandom", value); });
				UI::ElementHandle rotationRow = AddRow(context, body, "Random Tree Rotation", "Turn each placed tree at random");
				panel.randomTreeRotation = UI::Widgets::Checkbox(context, rotationRow, settings.randomTreeRotation,
																 [](bool value) { SetModeValue(&TerrainEditorSettings::randomTreeRotation, "randomTreeRotation", value); });
				UI::ElementHandle colorRow = AddRow(context, body, "Color Variation", "How much darker a placed tree may be");
				panel.treeColorVariation = AddSlider(context, colorRow, 0.0f, 1.0f, settings.treeColorVariation, 2,
													 [](f32 value) { SetModeValue(&TerrainEditorSettings::treeColorVariation, "treeColorVariation", value); });
				UI::ElementHandle buttons = AddRow(context, body, "", "");
				UI::Context* contextPtr = &context;
				AddButton(context, buttons, "Mass Place Trees...", "Place a number of the chosen tree over the whole terrain", [contextPtr]() {
					if (_active) {
						OpenMassPlace(*contextPtr, _active->terrain, {});
					}
				});
			}
		}

		void RefreshModeRows(UI::Context& context) {
			const TerrainEditorSettings& settings = GetSettings();
			const Panel& panel = _active->panel;
			if (panel.mode == SET_HEIGHT) {
				if (context.IsAlive(panel.height.field) && context.GetFocused() != panel.height.field) {
					UI::Widgets::SetNumberFieldValue(context, panel.height, settings.setHeightHeight, 2);
				}
				if (context.IsAlive(panel.space.root)) {
					UI::Widgets::SetDropdownSelection(context, panel.space, Spaces, IsLocal() ? 1u : 0u);
				}
			} else if (panel.mode == SMOOTH_HEIGHT) {
				UI::Widgets::SetSliderValue(context, panel.blur, -1.0f, 1.0f, settings.smoothBlurDirection);
			} else if (panel.mode == STAMP) {
				if (context.IsAlive(panel.stampHeight.field) && context.GetFocused() != panel.stampHeight.field) {
					UI::Widgets::SetNumberFieldValue(context, panel.stampHeight, settings.stampHeight, 2);
				}
				UI::Widgets::SetCheckboxValue(context, panel.subtract, settings.stampSubtract);
				UI::Widgets::SetSliderValue(context, panel.maxToAdd, 0.0f, 1.0f, settings.stampMaxToAdd);
			} else if (panel.mode == PAINT_TREES) {
				UI::Widgets::SetSliderValue(context, panel.treeDensity, 0.1f, 100.0f, settings.treeDensity);
				UI::Widgets::SetSliderValue(context, panel.treeHeight, 0.25f, 3.9f, settings.treeHeight);
				UI::Widgets::SetSliderValue(context, panel.treeHeightRandom, 0.0f, 1.0f, settings.treeHeightRandom);
				UI::Widgets::SetCheckboxValue(context, panel.lockTreeWidth, settings.lockTreeWidth);
				UI::Widgets::SetSliderValue(context, panel.treeWidth, 0.25f, 3.9f, settings.treeWidth);
				UI::Widgets::SetSliderValue(context, panel.treeWidthRandom, 0.0f, 1.0f, settings.treeWidthRandom);
				UI::Widgets::SetCheckboxValue(context, panel.randomTreeRotation, settings.randomTreeRotation);
				UI::Widgets::SetSliderValue(context, panel.treeColorVariation, 0.0f, 1.0f, settings.treeColorVariation);
			}
		}

		void BuildTilesRows(UI::Context& context, UI::ElementHandle body) {
			UI::ElementHandle line = context.CreateElement();
			context.AppendChild(body, line);
			context.SetHoverable(line, false);
			context.SetText(line, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontSmall),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), Modes[TILES].tooltip);
			UI::ElementHandle fillRow = AddRow(context, body, "Fill From Neighbors", "New tile continuing its neighbors' edges (off: a flat tile)");
			_active->panel.fill = UI::Widgets::Checkbox(context, fillRow, GetSettings().tilesFillFromNeighbors, [](bool value) {
				SetModeValue(&TerrainEditorSettings::tilesFillFromNeighbors, "tilesFillFromNeighbors", value);
			});
			UI::ElementHandle buttons = AddRow(context, body, "", "");
			AddButton(context, buttons, "Terrain Tiles", "Open the map of this terrain's tiles", []() {
				if (_active) {
					OpenTerrainTiles(_active->terrain);
				}
			});
		}

		SceneViewTools::PanelRefreshFn BuildPanel(UI::Context& context, UI::ElementHandle body, u32 mode) {
			if (!_active) {
				return {};
			}
			_active->panel = Panel{};
			_active->panel.context = &context;
			_active->panel.mode = mode;
			if (mode == TILES) {
				BuildTilesRows(context, body);
				_active->panel.built = true;
				return [](UI::Context& refreshed) {
					if (_active && _active->panel.built) {
						_active->panel.context = &refreshed;
						UI::Widgets::SetCheckboxValue(refreshed, _active->panel.fill, GetSettings().tilesFillFromNeighbors);
					}
				};
			}
			if (!SettingsOf(mode)) {
				UI::ElementHandle line = context.CreateElement();
				context.AppendChild(body, line);
				context.SetHoverable(line, false);
				const std::string_view text = mode < std::size(Modes) ? Modes[mode].tooltip : std::string_view{};
				context.SetText(line, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontSmall),
								EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), text);
				return {};
			}
			BuildBrushes(context, body);
			if (mode == PAINT_TEXTURE) {
				BuildLayers(context, body);
			}
			if (mode == PAINT_DETAILS) {
				BuildDetails(context, body);
			}
			if (mode == PAINT_TREES) {
				BuildTrees(context, body);
			}
			UI::ElementHandle sizeRow = AddRow(context, body, "Brush Size", "Brush's diameter in meters ([ and ])");
			_active->panel.size = AddSlider(context, sizeRow, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE, BrushSize(), 1, [](f32 value) { SetBrushSize(value); });
			UI::ElementHandle opacityRow = AddRow(context, body, "Opacity", "Strength of the brush (- and =)");
			_active->panel.opacity = AddSlider(context, opacityRow, 0.0f, 100.0f, Opacity(), 0, [](f32 value) { SetOpacity(value); });
			BuildModeRows(context, body, mode);
			_active->panel.built = true;
			return [](UI::Context& refreshed) {
				if (!_active || !_active->panel.built) {
					return;
				}
				_active->panel.context = &refreshed;
				UI::Widgets::SetSliderValue(refreshed, _active->panel.size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE, BrushSize());
				UI::Widgets::SetSliderValue(refreshed, _active->panel.opacity, 0.0f, 100.0f, Opacity());
				RefreshModeRows(refreshed);
				RefreshLayers(refreshed);
				RefreshDetails(refreshed);
				RefreshTrees(refreshed);
				const Guid chosen = ChosenBrush();
				for (BrushCell& cell : _active->panel.brushes) {
					if (refreshed.IsAlive(cell.element)) {
						PaintBrushCell(refreshed, cell, cell.guid == chosen);
					}
				}
			};
		}

		bool PlacementHit(const Ray& ray, f32& outDistance) {
			bool found = false;
			for (u32 index = 0; index < Terrain::GetEnabledCount(); ++index) {
				const Terrain* terrain = Terrain::GetEnabled(index);
				TerrainHit hit;
				if (terrain && terrain->Raycast(ray, RAY_REACH, hit) && (!found || hit.distance < outDistance)) {
					found = true;
					outDistance = hit.distance;
				}
			}
			return found;
		}

	} // anonymous namespace

	void RegisterTool(const void* owner) {
		SceneViewTools::ToolDesc desc;
		desc.name = str(ToolName);
		desc.tooltip = "Sculpt and paint the terrain";
		desc.icon = EditorIcons::Glyph::ToolTerrain;
		desc.component = Terrain::GetReflectType()->name;
		for (const ModeInfo& mode : Modes) {
			desc.modes.push_back({str(mode.name), str(mode.tooltip), mode.icon, mode.separatorBefore});
		}
		desc.activate = &OnActivate;
		desc.deactivate = &OnDeactivate;
		desc.setMode = &OnSetMode;
		desc.pointer = &OnPointer;
		desc.key = &OnKey;
		desc.tick = &OnTick;
		desc.draw = &OnDraw;
		desc.panel = &BuildPanel;
		if (!SceneViewTools::Register(std::move(desc), owner)) {
			SLT_LOG_WARN("Terrain", "couldn't register the Terrain tool");
		}
		EditorViewportOps::RegisterPlacementSurface(&PlacementHit, owner);
	}

	void ShutdownTool() {
		OnDeactivate();
	}

} // namespace Shalltear::TerrainEditor
