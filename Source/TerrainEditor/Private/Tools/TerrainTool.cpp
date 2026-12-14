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

#include "Brushes/TerrainBrush.h"
#include "Draw/Pools.h"
#include "Edit/TerrainCursor.h"
#include "Edit/TerrainStroke.h"
#include "TerrainRuntime.h"
#include "Tools/TerrainEditing.h"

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
			{"Paint Details", "Paint grass and small plants", EditorIcons::Glyph::TerrainPaintDetails, false},
			{"Paint Trees", "Place trees", EditorIcons::Glyph::TerrainPaintTrees, false},
			{"Tiles", "Click an outlined cell to add a tile (Shift+click to remove one)", EditorIcons::Glyph::TerrainTiles, true},
		};

		struct Stroking {
			std::unique_ptr<TerrainTools::TerrainStroke> stroke;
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
			bool built = false;
		};

		struct ActiveTool {
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			u64 terrain = 0;
			Vec3 point{};
			f32 distance = 0.0f;
			u8 layer = NO_TERRAIN_LAYER;
			bool cursor = false;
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
			Panel panel;
		};

		ActiveTool* _active = nullptr;
		u64 _seed = 1;

		Terrain* TerrainOf(u64 instanceId) {
			Object* object = instanceId != 0 ? ObjectRegistry::Resolve(instanceId) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		f32 BrushSize() {
			return std::clamp(GetSettings().raiseLowerSize, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE);
		}

		f32 BrushRadius() {
			return BrushSize() * 0.5f;
		}

		f32 Opacity() {
			return std::clamp(GetSettings().raiseLowerOpacity, 0.0f, 100.0f);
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
			const Guid chosen = Guid::FromString(GetSettings().raiseLowerBrush);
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
			Terrain* terrain = _active->cursor && _active->mode == RAISE_OR_LOWER ? TerrainOf(_active->terrain) : nullptr;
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
				live->raiseLowerBrush = guid.ToString();
				NoteSettingChanged("raiseLowerBrush");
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
				live->raiseLowerSize = std::clamp(size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE);
				NoteSettingChanged("raiseLowerSize");
			}
		}

		void SetOpacity(f32 opacity) {
			if (TerrainEditorSettings* live = GetLiveSettings()) {
				live->raiseLowerOpacity = std::clamp(opacity, 0.0f, 100.0f);
				NoteSettingChanged("raiseLowerOpacity");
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
			if (!_active->asked) {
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
				PushStroke(stroking.hot, std::move(stroking.stroke->GetUndo()), Modes[RAISE_OR_LOWER].name);
			}
			MarkHeatedDirty(*stroking.hot);
			stroking = Stroking{};
			_active->asked = false;
		}

		bool BeginStroke(const SceneViewTools::PointerEvent& event) {
			Terrain* terrain = TerrainOf(_active->terrain);
			TerrainTools::EditorSource* source = terrain ? FindEditorSource(*terrain) : nullptr;
			if (!source || !source->GetHotTiles()) {
				return false;
			}
			EnsureBrush();
			TerrainTools::StrokeBrush brush = _active->brush.stroke;
			brush.radius = BrushRadius();
			brush.opacity = Opacity() / 100.0f;
			Stroking& stroking = _active->stroking;
			stroking.source = source;
			stroking.hot = source->GetHotTiles();
			stroking.terrain = terrain->GetInstanceId();
			stroking.stroke = std::make_unique<TerrainTools::TerrainStroke>(
				stroking.hot, source->GetReader(), event.shift ? TerrainTools::StrokeOperation::Lower : TerrainTools::StrokeOperation::Raise, brush, ++_seed);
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
			stroking.stroke->SetOperation(event.shift ? TerrainTools::StrokeOperation::Lower : TerrainTools::StrokeOperation::Raise);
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
				if (_active->mode == RAISE_OR_LOWER) {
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

		void OnTick(f32) {
			if (_active) {
				ShowBrush();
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

		void OnDraw(GizmoDrawContext& context) {
			const Terrain* terrain = _active && _active->cursor ? TerrainOf(_active->terrain) : nullptr;
			if (!terrain || !context.overlayLines) {
				return;
			}
			const Color32 color = TerrainTools::CursorRingColor(EditorTheme::GetColor32(EditorTheme::ColorToken::Accent), _active->level);
			TerrainTools::AppendCursorRing(
				*context.overlayLines, [terrain](f32 x, f32 z, f32& outHeight) { return terrain->SampleHeight(Vec3(x, 0.0f, z), outHeight); },
				_active->point, BrushRadius(), color);
		}

		void OnActivate(std::span<const Handle<Component>> targets, u32 mode) {
			if (!_active) {
				_active = New<ActiveTool>(MemTag::Editor);
			}
			_active->targets.assign(targets.begin(), targets.end());
			_active->cursor = false;
			_active->mode = mode;
		}

		void OnSetMode(u32 mode) {
			if (_active) {
				FinishStroke(true);
				_active->mode = mode;
				ShowBrush();
			}
		}

		void OnDeactivate() {
			if (!_active) {
				return;
			}
			FinishStroke(true);
			_active->cursor = false;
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

		SceneViewTools::PanelRefreshFn BuildPanel(UI::Context& context, UI::ElementHandle body, u32 mode) {
			if (!_active) {
				return {};
			}
			_active->panel = Panel{};
			_active->panel.context = &context;
			if (mode != RAISE_OR_LOWER) {
				UI::ElementHandle line = context.CreateElement();
				context.AppendChild(body, line);
				context.SetHoverable(line, false);
				const std::string_view text = mode < std::size(Modes) ? Modes[mode].tooltip : std::string_view{};
				context.SetText(line, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontSmall),
								EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), text);
				return {};
			}
			BuildBrushes(context, body);
			UI::ElementHandle sizeRow = AddRow(context, body, "Brush Size", "Brush's diameter in meters ([ and ])");
			_active->panel.size = AddSlider(context, sizeRow, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE, BrushSize(), 1, [](f32 value) { SetBrushSize(value); });
			UI::ElementHandle opacityRow = AddRow(context, body, "Opacity", "Strength of the brush (- and =)");
			_active->panel.opacity = AddSlider(context, opacityRow, 0.0f, 100.0f, Opacity(), 0, [](f32 value) { SetOpacity(value); });
			_active->panel.built = true;
			return [](UI::Context& refreshed) {
				if (!_active || !_active->panel.built) {
					return;
				}
				_active->panel.context = &refreshed;
				UI::Widgets::SetSliderValue(refreshed, _active->panel.size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE, BrushSize());
				UI::Widgets::SetSliderValue(refreshed, _active->panel.opacity, 0.0f, 100.0f, Opacity());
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
