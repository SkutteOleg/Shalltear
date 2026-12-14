#include "TerrainEditor.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/EditorViewportOps.h"
#include "Shalltear/Editor/SceneViewTools.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Edit/TerrainCursor.h"

#include <iterator>
#include <limits>

namespace Shalltear::TerrainEditor {

	namespace {

		using SceneViewTools::PointerKind;

		constexpr std::string_view ToolName = "Terrain";

		constexpr f32 RAY_REACH = 1.0e6f;
		constexpr f32 DEFAULT_BRUSH_SIZE = 25.0f;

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

		struct ActiveTool {
			Vector<Handle<Component>> targets{GetMemoryResource(MemTag::Editor)};
			u64 terrain = 0;
			Vec3 point{};
			f32 distance = 0.0f;
			u8 layer = NO_TERRAIN_LAYER;
			bool cursor = false;
			u8 level = 0;
		};

		ActiveTool* _active = nullptr;
		f32 _brushSize = DEFAULT_BRUSH_SIZE;

		Terrain* TerrainOf(u64 instanceId) {
			Object* object = instanceId != 0 ? ObjectRegistry::Resolve(instanceId) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		f32 BrushRadius() {
			return _brushSize * 0.5f;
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
				SceneViewTools::SetStatus({});
				return false;
			}
			TerrainSample sample;
			_active->level = terrain->Sample(_active->point, sample) ? sample.level : std::numeric_limits<u8>::max();
			SceneViewTools::SetStatus(TerrainTools::CursorStatus(_active->point, OriginOf(*terrain), TileSizeOf(*terrain), LayerName(*terrain, _active->layer)));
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

		bool OnPointer(const SceneViewTools::PointerEvent& event) {
			if (!_active) {
				return false;
			}
			switch (event.kind) {
			case PointerKind::Hover:
			case PointerKind::Drag:
				Aim(event.ray);
				return true;
			case PointerKind::Press:
				return Aim(event.ray) && !OtherObjectInFront(event.ray);
			case PointerKind::Release:
			case PointerKind::Cancel:
				return true;
			case PointerKind::Leave:
				_active->cursor = false;
				SceneViewTools::SetStatus({});
				return true;
			}
			return false;
		}

		bool OnKey(Key key, bool shift, bool control) {
			if (!_active || !_active->cursor || key != Key::F || shift || control) {
				return false;
			}
			SceneViewTools::RequestFrame(TerrainTools::CursorFrameBounds(_active->point, BrushRadius()));
			return true;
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
			(void)mode;
		}

		void OnDeactivate() {
			if (_active) {
				Delete(_active);
				_active = nullptr;
			}
		}

		SceneViewTools::PanelRefreshFn BuildPanel(UI::Context& context, UI::ElementHandle body, u32 mode) {
			UI::ElementHandle line = context.CreateElement();
			context.AppendChild(body, line);
			context.SetHoverable(line, false);
			const std::string_view text = mode < std::size(Modes) ? Modes[mode].tooltip : std::string_view{};
			context.SetText(line, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontSmall),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), text);
			return {};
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
		desc.pointer = &OnPointer;
		desc.key = &OnKey;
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
