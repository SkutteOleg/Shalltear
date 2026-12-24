#include "Tiles/TerrainTilesPanel.h"

#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/RenderList.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/EditorPanel.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/PanelManager.h"
#include "Shalltear/Editor/SceneViewTools.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainViewer.h"

#include "Assets/TileAssetAccess.h"
#include "Edit/HotTiles.h"
#include "Edit/TerrainEditOps.h"
#include "Store/PageStore.h"
#include "TerrainRuntime.h"
#include "Tiles/TerrainExchangeDialogs.h"
#include "Tiles/TerrainTileOps.h"
#include "Tools/TerrainEditing.h"
#include "Tools/TerrainTreeOps.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <limits>

namespace Shalltear::TerrainEditor {

	namespace {

		using EditorTheme::ColorToken;
		using EditorTheme::MetricToken;
		using TerrainImpl::TileCoord;

		constexpr StringHash MapClass = StringHash("ed-terrain-tiles-map");
		constexpr StringHash TitleClass = StringHash("ed-terrain-tiles-title");
		constexpr StringHash StatusClass = StringHash("ed-terrain-tiles-status");
		constexpr f32 MIN_CELL_PX = 2.0f;
		constexpr f32 MAX_CELL_PX = 512.0f;
		constexpr f32 ZOOM_STEP = 1.2f;
		constexpr f32 DRAG_START_PX = 4.0f;
		constexpr u32 PICTURE_TEXELS = 8;
		constexpr u32 PICTURE_MAX_TEXELS = 2048;
		constexpr f64 REBUILD_SECONDS = 0.5;
		constexpr f32 MARK_PX = 6.0f;

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		Terrain* TerrainOnObject(Object* object) {
			if (!object || !TypeRegistry::IsDerivedFrom(object->GetType(), SceneObject::GetReflectType())) {
				return nullptr;
			}
			return static_cast<SceneObject*>(object)->GetComponent<Terrain>().Get();
		}

		bool Before(const TileCoord& a, const TileCoord& b) {
			return a.z != b.z ? a.z < b.z : a.x < b.x;
		}

		bool Same(const TileCoord& a, const TileCoord& b) {
			return a.x == b.x && a.z == b.z;
		}

		bool Contains(std::span<const TileCoord> list, const TileCoord& cell) {
			return std::any_of(list.begin(), list.end(), [&cell](const TileCoord& other) { return Same(other, cell); });
		}

		f32 TileSizeOf(const TerrainAsset& asset) {
			return static_cast<f32>(TERRAIN_PAGE_CELLS * asset.tilePages) * asset.spacing;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
		}

		f32 TextPx() {
			return EditorTheme::GetMetric(MetricToken::FontBody);
		}

		Color WithAlpha(Color color, f32 alpha) {
			color.a = alpha;
			return color;
		}

	} // anonymous namespace

	class TerrainTilesPanel final : public EditorPanel {
	public:
		SLT_REFLECT_CLASS(TerrainTilesPanel)
		SLT_REFLECT_PARENT(EditorPanel)
		SLT_REFLECT_CREATABLE()
		SLT_EDITOR_PANEL_NAME("Terrain Tiles")
		SLT_EDITOR_PANEL_CATEGORY("Terrain")
		SLT_REFLECT_FIELD(viewX)
		SLT_REFLECT_FIELD(viewZ)
		SLT_REFLECT_FIELD(cellPx)
		SLT_END_REFLECT()

		f32 viewX = 0.0f;
		f32 viewZ = 0.0f;
		f32 cellPx = 0.0f;

		TerrainTilesPanel() = default;
		~TerrainTilesPanel() override { DropPicture(); }

		void Follow(u64 terrain) {
			if (terrain == _terrain) {
				return;
			}
			_terrain = terrain;
			_selection.clear();
			_fitPending = true;
			_builtKey = std::numeric_limits<u64>::max();
		}

		void OnOpen() override { FollowSelection(); }
		void OnClose() override { DropPicture(); }
		void OnSelectionChanged() override { FollowSelection(); }
		void OnTick(f32 deltaSeconds) override;
	protected:
		void OnBuildContent(UI::Context& context, UI::ElementHandle root) override;
	private:
		struct TileShade {
			TileCoord coord;
			f32 low = 0.0f;
			f32 high = 0.0f;
		};

		void FollowSelection();
		Terrain* Followed() const { return TerrainById(_terrain); }
		void DropPicture();
		u64 ChangeKey(Terrain& terrain) const;
		void BuildPicture(Terrain& terrain);
		void ListTiles(const TerrainAsset& asset);
		bool Fit(UI::Context& context);
		UI::Rect MapRect(UI::Context& context) const;
		UI::Rect CellRect(const UI::Rect& map, const TileCoord& cell) const;
		TileCoord CellAt(const UI::Rect& map, Vec2 point) const;
		bool IsTile(const TileCoord& cell) const;
		bool IsFrontier(const TileCoord& cell) const;
		void Paint(UI::Context& context, UI::PaintScope& paint);
		void Press(UI::Context& context);
		void Click(UI::Context& context);
		void EndDrag(UI::Context& context);
		void OpenMenu(UI::Context& context);
		void Zoom(UI::Context& context, f32 notches);
		void Pan(Vec2 deltaPx);
		void FrameCells(std::span<const TileCoord> cells);
		void ShowText(UI::Context& context);
		void SplitSelection(Vector<TileCoord>& tiles, Vector<TileCoord>& empty) const;

		u64 _terrain = 0;
		Vector<TileCoord> _tiles{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> _frontier{GetMemoryResource(MemTag::Editor)};
		Vector<TileShade> _shades{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> _selection{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> _hot{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> _unsaved{GetMemoryResource(MemTag::Editor)};
		Vector<Vec3> _viewers{GetMemoryResource(MemTag::Editor)};
		Vector<Vec3> _cameras{GetMemoryResource(MemTag::Editor)};
		TextureAsset* _picture = nullptr;
		i32 _pictureX = 0;
		i32 _pictureZ = 0;
		u32 _pictureTilesX = 0;
		u32 _pictureTilesZ = 0;
		u64 _builtKey = std::numeric_limits<u64>::max();
		f64 _builtAt = -1.0e9;
		f32 _tileSize = 0.0f;
		Vec3 _origin{};
		bool _fitPending = true;
		UI::ElementHandle _title;
		UI::ElementHandle _map;
		UI::ElementHandle _status;
		Vec2 _pressAt{};
		Vec2 _dragTo{};
		TileCoord _pressCell{};
		bool _pressCtrl = false;
		bool _dragging = false;
		bool _suppressClick = false;
		bool _hovering = false;
		TileCoord _hover{};
		const TerrainAsset* _listedAsset = nullptr;
		u64 _listedLayout = 0;
	};

	void TerrainTilesPanel::FollowSelection() {
		if (Terrain* chosen = TerrainOnObject(EditorSelection::GetActive().Get())) {
			Follow(chosen->GetInstanceId());
		} else if (!Followed() && Terrain::GetEnabledCount() > 0) {
			Follow(Terrain::GetEnabled(0)->GetInstanceId());
		}
	}

	void TerrainTilesPanel::DropPicture() {
		if (_picture) {
			_picture->NotifyUnloaded();
			Delete(_picture);
			_picture = nullptr;
		}
	}

	u64 TerrainTilesPanel::ChangeKey(Terrain& terrain) const {
		u64 key = 1469598103934665603ull;
		const auto mix = [&key](u64 value) { key = (key ^ value) * 1099511628211ull; };
		mix(reinterpret_cast<uintptr_t>(_listedAsset));
		mix(_listedLayout);
		if (const TerrainImpl::TerrainRuntime* runtime = TerrainImpl::TerrainAccess::GetRuntime(terrain)) {
			const TerrainImpl::StoreCounters& counters = runtime->GetStore().GetCounters();
			mix(counters.uploads);
			mix(counters.refreshes);
			mix(counters.patches);
			mix(counters.dropped);
		}
		mix(static_cast<u64>(std::bit_cast<u32>(_origin.x)));
		mix(static_cast<u64>(std::bit_cast<u32>(_origin.z)));
		return key;
	}

	void TerrainTilesPanel::BuildPicture(Terrain& terrain) {
		DropPicture();
		_shades.clear();
		if (_tiles.empty() || !(_tileSize > 0.0f)) {
			return;
		}
		i32 lowX = _tiles[0].x;
		i32 lowZ = _tiles[0].z;
		i32 highX = lowX;
		i32 highZ = lowZ;
		for (const TileCoord& tile : _tiles) {
			lowX = std::min(lowX, tile.x);
			lowZ = std::min(lowZ, tile.z);
			highX = std::max(highX, tile.x);
			highZ = std::max(highZ, tile.z);
		}
		const u32 tilesX = static_cast<u32>(highX - lowX + 1);
		const u32 tilesZ = static_cast<u32>(highZ - lowZ + 1);
		const u32 texels = std::clamp(PICTURE_MAX_TEXELS / std::max(tilesX, tilesZ), 1u, PICTURE_TEXELS);
		const u32 width = tilesX * texels;
		const u32 height = tilesZ * texels;
		Vector<u8> pixels(static_cast<size_t>(width) * height * 4, u8{0}, GetMemoryResource(MemTag::Editor));
		const Vec3 light = Vec3(-0.45f, 0.8f, -0.4f).Normalized();
		const f32 step = _tileSize / static_cast<f32>(texels);
		Vector<f32> heights((texels + 1) * (texels + 1), 0.0f, GetMemoryResource(MemTag::Editor));
		Vector<u8> holes((texels + 1) * (texels + 1), u8{0}, GetMemoryResource(MemTag::Editor));
		for (const TileCoord& tile : _tiles) {
			TileShade shade;
			shade.coord = tile;
			shade.low = std::numeric_limits<f32>::max();
			shade.high = std::numeric_limits<f32>::lowest();
			bool any = false;
			for (u32 row = 0; row <= texels; ++row) {
				for (u32 column = 0; column <= texels; ++column) {
					const Vec3 at(_origin.x + (static_cast<f32>(tile.x) * _tileSize) + static_cast<f32>(column) * step, 0.0f,
								  _origin.z + (static_cast<f32>(tile.z) * _tileSize) + static_cast<f32>(row) * step);
					TerrainSample sample;
					const size_t index = static_cast<size_t>(row) * (texels + 1) + column;
					if (terrain.Sample(at, sample)) {
						heights[index] = sample.height;
						holes[index] = sample.hole ? 1 : 0;
						shade.low = std::min(shade.low, sample.height);
						shade.high = std::max(shade.high, sample.height);
						any = true;
					} else {
						heights[index] = std::numeric_limits<f32>::quiet_NaN();
						holes[index] = 0;
					}
				}
			}
			if (!any) {
				shade.low = _origin.y;
				shade.high = _origin.y;
			}
			_shades.push_back(shade);
			for (u32 row = 0; row < texels; ++row) {
				for (u32 column = 0; column < texels; ++column) {
					const size_t at = static_cast<size_t>(row) * (texels + 1) + column;
					const f32 h00 = heights[at];
					const f32 h10 = heights[at + 1];
					const f32 h01 = heights[at + texels + 1];
					const f32 h11 = heights[at + texels + 2];
					u8 value = 64;
					if (std::isfinite(h00) && std::isfinite(h10) && std::isfinite(h01) && std::isfinite(h11)) {
						const f32 dx = ((h10 + h11) - (h00 + h01)) * 0.5f / step;
						const f32 dz = ((h01 + h11) - (h00 + h10)) * 0.5f / step;
						const Vec3 normal = Vec3(-dx, 1.0f, -dz).Normalized();
						const f32 lit = std::clamp(Vec3::Dot(normal, light), 0.0f, 1.0f);
						value = static_cast<u8>(std::lround(70.0f + 170.0f * lit));
					}
					if (holes[at] && holes[at + 1] && holes[at + texels + 1] && holes[at + texels + 2]) {
						value = 24;
					}
					const u32 pixelX = static_cast<u32>(tile.x - lowX) * texels + column;
					const u32 pixelY = static_cast<u32>(highZ - tile.z) * texels + (texels - 1 - row);
					u8* pixel = &pixels[(static_cast<size_t>(pixelY) * width + pixelX) * 4];
					pixel[0] = value;
					pixel[1] = value;
					pixel[2] = value;
					pixel[3] = 255;
				}
			}
		}
		TextureAsset* texture = New<TextureAsset>(MemTag::Editor);
		texture->size = Vec2I(static_cast<i32>(width), static_cast<i32>(height));
		texture->format = RHI::Format::RGBA8Unorm;
		texture->storedMipLevels = 1;
		texture->settings.sRGB = false;
		texture->settings.generateMips = false;
		texture->settings.filter = TextureFilter::Bilinear;
		texture->settings.addressMode = RHI::AddressMode::ClampToEdge;
		texture->pixels.assign(pixels.begin(), pixels.end());
		texture->NotifyLoaded();
		_picture = texture;
		_pictureX = lowX;
		_pictureZ = highZ;
		_pictureTilesX = tilesX;
		_pictureTilesZ = tilesZ;
	}

	void TerrainTilesPanel::ListTiles(const TerrainAsset& asset) {
		_tiles.clear();
		for (u32 index = 0; index < asset.GetTileCount(); ++index) {
			TerrainTileRef tile;
			if (asset.GetTile(index, tile)) {
				_tiles.push_back(TileCoord{tile.x, tile.z});
			}
		}
		std::sort(_tiles.begin(), _tiles.end(), Before);
		_frontier.clear();
		constexpr i32 Sides[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
		for (const TileCoord& tile : _tiles) {
			for (const auto& side : Sides) {
				const TileCoord near{tile.x + side[0], tile.z + side[1]};
				if (!IsTile(near)) {
					_frontier.push_back(near);
				}
			}
		}
		std::sort(_frontier.begin(), _frontier.end(), Before);
		_frontier.erase(std::unique(_frontier.begin(), _frontier.end(), Same), _frontier.end());
		std::erase_if(_selection, [this](const TileCoord& cell) { return !IsTile(cell) && !IsFrontier(cell); });
	}

	bool TerrainTilesPanel::IsFrontier(const TileCoord& cell) const {
		return std::binary_search(_frontier.begin(), _frontier.end(), cell, Before);
	}

	bool TerrainTilesPanel::IsTile(const TileCoord& cell) const {
		return std::binary_search(_tiles.begin(), _tiles.end(), cell, Before);
	}

	UI::Rect TerrainTilesPanel::MapRect(UI::Context& context) const {
		return context.IsAlive(_map) ? context.GetLayout(_map).borderBox : UI::Rect{};
	}

	UI::Rect TerrainTilesPanel::CellRect(const UI::Rect& map, const TileCoord& cell) const {
		const f32 centerX = map.x + map.w * 0.5f;
		const f32 centerY = map.y + map.h * 0.5f;
		const f32 left = centerX + (static_cast<f32>(cell.x) - viewX) * cellPx;
		const f32 top = centerY - (static_cast<f32>(cell.z) + 1.0f - viewZ) * cellPx;
		return UI::Rect{left, top, cellPx, cellPx};
	}

	TileCoord TerrainTilesPanel::CellAt(const UI::Rect& map, Vec2 point) const {
		const f32 centerX = map.x + map.w * 0.5f;
		const f32 centerY = map.y + map.h * 0.5f;
		const f32 size = cellPx > 0.0f ? cellPx : 1.0f;
		return TileCoord{static_cast<i32>(std::floor(viewX + (point.x - centerX) / size)), static_cast<i32>(std::floor(viewZ - (point.y - centerY) / size))};
	}

	bool TerrainTilesPanel::Fit(UI::Context& context) {
		const UI::Rect map = MapRect(context);
		if (_tiles.empty() || map.w < 8.0f || map.h < 8.0f) {
			return false;
		}
		i32 lowX = _tiles[0].x;
		i32 lowZ = _tiles[0].z;
		i32 highX = lowX;
		i32 highZ = lowZ;
		for (const TileCoord& tile : _tiles) {
			lowX = std::min(lowX, tile.x);
			lowZ = std::min(lowZ, tile.z);
			highX = std::max(highX, tile.x);
			highZ = std::max(highZ, tile.z);
		}
		const f32 spanX = static_cast<f32>(highX - lowX + 3);
		const f32 spanZ = static_cast<f32>(highZ - lowZ + 3);
		cellPx = std::clamp(std::min(map.w / spanX, map.h / spanZ), MIN_CELL_PX, MAX_CELL_PX);
		viewX = static_cast<f32>(lowX + highX + 1) * 0.5f;
		viewZ = static_cast<f32>(lowZ + highZ + 1) * 0.5f;
		return true;
	}

	void TerrainTilesPanel::OnTick(f32) {
		UI::Context* context = GetPanelContext();
		Terrain* terrain = Followed();
		if (!terrain) {
			FollowSelection();
			terrain = Followed();
		}
		const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
		if (!terrain || !asset) {
			_tiles.clear();
			_frontier.clear();
			_listedAsset = nullptr;
			_shades.clear();
			DropPicture();
			if (context) {
				ShowText(*context);
			}
			return;
		}
		_origin = OriginOf(*terrain);
		_tileSize = TileSizeOf(*asset);
		const u64 layout = TerrainImpl::TerrainAssetAccess::GetLayoutRevision(*asset);
		if (asset != _listedAsset || layout != _listedLayout) {
			ListTiles(*asset);
			_listedAsset = asset;
			_listedLayout = layout;
		}
		_hot.clear();
		_unsaved.clear();
		if (std::shared_ptr<TerrainTools::HotTileSet> hot = TerrainTools::FindHotTiles(asset->assetId)) {
			hot->ListHot(_hot);
			for (const TileCoord& tile : _hot) {
				const TerrainTools::HotTile* found = hot->Find(tile.x, tile.z);
				if (found && found->dirty) {
					_unsaved.push_back(tile);
				}
			}
		}
		_viewers.clear();
		for (u32 index = 0; index < TerrainViewer::GetEnabledCount(); ++index) {
			const TerrainViewer* viewer = TerrainViewer::GetEnabled(index);
			const SceneObject* owner = viewer ? viewer->GetOwner().Get() : nullptr;
			if (owner) {
				_viewers.push_back(owner->GetWorldPosition() - _origin);
			}
		}
		_cameras.clear();
		if (const TerrainImpl::TerrainRuntime* runtime = TerrainImpl::TerrainAccess::GetRuntime(*terrain)) {
			for (const Vec3& view : runtime->GetDrawnViews()) {
				_cameras.push_back(view);
			}
		}
		const u64 key = ChangeKey(*terrain);
		const f64 now = Time::GetRealtimeSinceStartup();
		if (key != _builtKey && (_builtKey == std::numeric_limits<u64>::max() || now - _builtAt >= REBUILD_SECONDS)) {
			BuildPicture(*terrain);
			_builtKey = key;
			_builtAt = now;
		}
		if (context && (_fitPending || cellPx <= 0.0f) && Fit(*context)) {
			_fitPending = false;
		}
		if (context) {
			_hovering = context->IsAlive(_map) && context->GetHovered() == _map;
			if (_hovering) {
				_hover = CellAt(MapRect(*context), context->GetPointerPosition(_map));
			}
			ShowText(*context);
		}
	}

	void TerrainTilesPanel::SplitSelection(Vector<TileCoord>& tiles, Vector<TileCoord>& empty) const {
		tiles.clear();
		empty.clear();
		for (const TileCoord& cell : _selection) {
			(IsTile(cell) ? tiles : empty).push_back(cell);
		}
	}

	void TerrainTilesPanel::ShowText(UI::Context& context) {
		const Terrain* terrain = Followed();
		if (context.IsAlive(_title)) {
			const SceneObject* owner = terrain ? terrain->GetOwner().Get() : nullptr;
			str title = "Select a terrain object";
			if (owner) {
				title = std::format("{}: {} tile(s)", owner->name, GroupedCount(_tiles.size()));
				if (!_unsaved.empty()) {
					title += std::format(", {} unsaved", GroupedCount(_unsaved.size()));
				}
			}
			context.SetTextString(_title, title);
		}
		if (!context.IsAlive(_status)) {
			return;
		}
		if (_hovering && terrain) {
			if (IsTile(_hover)) {
				str marks;
				if (Contains(_unsaved, _hover)) {
					marks = " (unsaved)";
				} else if (Contains(_hot, _hover)) {
					marks = " (in memory)";
				}
				context.SetTextString(_status, std::format("Tile {}, {}{}", _hover.x, _hover.z, marks));
			} else {
				context.SetTextString(_status, std::format("Empty cell {}, {}", _hover.x, _hover.z));
			}
			return;
		}
		Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> empty{GetMemoryResource(MemTag::Editor)};
		SplitSelection(tiles, empty);
		if (tiles.empty() && empty.empty()) {
			context.SetTextString(_status, "Click, Ctrl+click or drag to select (right click for the menu)");
		} else {
			context.SetTextString(_status, std::format("{} tile(s) + {} empty cell(s) selected", tiles.size(), empty.size()));
		}
	}

	void TerrainTilesPanel::Paint(UI::Context& context, UI::PaintScope& paint) {
		const UI::Rect map = MapRect(context);
		paint.EmitQuad(map, EditorTheme::GetColor(ColorToken::GraphBackground));
		if (_tiles.empty() || cellPx <= 0.0f) {
			return;
		}
		const f32 centerX = map.x + map.w * 0.5f;
		const f32 centerY = map.y + map.h * 0.5f;
		const i32 firstX = static_cast<i32>(std::floor(viewX - (map.w * 0.5f) / cellPx)) - 1;
		const i32 lastX = static_cast<i32>(std::ceil(viewX + (map.w * 0.5f) / cellPx)) + 1;
		const i32 firstZ = static_cast<i32>(std::floor(viewZ - (map.h * 0.5f) / cellPx)) - 1;
		const i32 lastZ = static_cast<i32>(std::ceil(viewZ + (map.h * 0.5f) / cellPx)) + 1;
		const auto shown = [&](const TileCoord& cell) { return cell.x >= firstX && cell.x <= lastX && cell.z >= firstZ && cell.z <= lastZ; };
		const Color edge = EditorTheme::GetColor(ColorToken::EdgeLight);
		const Color faint = EditorTheme::GetColor(ColorToken::TextFaint);
		const bool textured = _picture && _picture->texture.IsValid() && _pictureTilesX > 0 && _pictureTilesZ > 0;
		for (const TileCoord& tile : _tiles) {
			if (!shown(tile)) {
				continue;
			}
			const UI::Rect cell = CellRect(map, tile);
			if (textured) {
				const f32 u = static_cast<f32>(tile.x - _pictureX) / static_cast<f32>(_pictureTilesX);
				const f32 v = static_cast<f32>(_pictureZ - tile.z) / static_cast<f32>(_pictureTilesZ);
				const UI::Rect uv{u, v, 1.0f / static_cast<f32>(_pictureTilesX), 1.0f / static_cast<f32>(_pictureTilesZ)};
				paint.EmitTexturedQuad(cell, _picture->texture, uv, Color::White());
			} else {
				paint.EmitQuad(cell, EditorTheme::GetColor(ColorToken::Well));
			}
			if (cellPx >= 6.0f) {
				paint.EmitRing(cell, UI::Edges{1.0f, 1.0f, 1.0f, 1.0f}, edge);
			}
		}
		for (const TileCoord& empty : _frontier) {
			if (shown(empty) && cellPx >= 6.0f) {
				const UI::Rect cell = CellRect(map, empty);
				paint.EmitRing(UI::Rect{cell.x + 2.0f, cell.y + 2.0f, cell.w - 4.0f, cell.h - 4.0f}, UI::Edges{1.0f, 1.0f, 1.0f, 1.0f}, faint);
			}
		}
		const Color warn = EditorTheme::GetColor(ColorToken::StatusWarn);
		const Color accent = EditorTheme::GetColor(ColorToken::Accent);
		const f32 mark = std::min(MARK_PX, cellPx * 0.4f);
		for (const TileCoord& tile : _hot) {
			if (shown(tile)) {
				const UI::Rect cell = CellRect(map, tile);
				paint.EmitQuad(UI::Rect{cell.x + 2.0f, cell.y + 2.0f, mark, mark}, Contains(_unsaved, tile) ? warn : accent, UI::Radii::All(mark * 0.5f));
			}
		}
		for (const TileCoord& tile : _unsaved) {
			if (shown(tile)) {
				paint.EmitRing(CellRect(map, tile), UI::Edges{2.0f, 2.0f, 2.0f, 2.0f}, warn);
			}
		}
		const Color selected = EditorTheme::GetColor(ColorToken::Selected);
		for (const TileCoord& cell : _selection) {
			if (shown(cell)) {
				const UI::Rect rect = CellRect(map, cell);
				paint.EmitQuad(rect, WithAlpha(selected, 0.35f));
				paint.EmitRing(rect, UI::Edges{2.0f, 2.0f, 2.0f, 2.0f}, accent);
			}
		}
		const auto dot = [&](const Vec3& local, Color color, f32 size) {
			const f32 x = centerX + (local.x / _tileSize - viewX) * cellPx;
			const f32 y = centerY - (local.z / _tileSize - viewZ) * cellPx;
			paint.EmitQuad(UI::Rect{x - size * 0.5f, y - size * 0.5f, size, size}, color, UI::Radii::All(size * 0.5f));
		};
		if (_tileSize > 0.0f) {
			for (const Vec3& viewer : _viewers) {
				dot(viewer, EditorTheme::GetColor(ColorToken::Text), 7.0f);
			}
			for (const Vec3& camera : _cameras) {
				dot(camera, accent, 9.0f);
			}
		}
		if (_dragging) {
			const UI::Rect band{std::min(_pressAt.x, _dragTo.x), std::min(_pressAt.y, _dragTo.y), std::abs(_dragTo.x - _pressAt.x), std::abs(_dragTo.y - _pressAt.y)};
			paint.EmitQuad(band, EditorTheme::GetColor(ColorToken::GraphMarquee));
			paint.EmitRing(band, UI::Edges{1.0f, 1.0f, 1.0f, 1.0f}, EditorTheme::GetColor(ColorToken::GraphMarqueeEdge));
		}
	}

	void TerrainTilesPanel::Press(UI::Context& context) {
		_pressAt = context.GetPointerPosition(_map);
		_dragTo = _pressAt;
		_pressCell = CellAt(MapRect(context), _pressAt);
		_pressCtrl = HasFlag(context.GetPressMods(), KeyMod::Ctrl);
		_dragging = false;
		_suppressClick = false;
	}

	void TerrainTilesPanel::Click(UI::Context& context) {
		if (_dragging || _suppressClick) {
			_suppressClick = false;
			return;
		}
		if (!IsTile(_pressCell) && !IsFrontier(_pressCell)) {
			if (!_pressCtrl) {
				_selection.clear();
			}
			ShowText(context);
			return;
		}
		if (_pressCtrl) {
			const auto at = std::find_if(_selection.begin(), _selection.end(), [this](const TileCoord& cell) { return Same(cell, _pressCell); });
			if (at == _selection.end()) {
				_selection.push_back(_pressCell);
			} else {
				_selection.erase(at);
			}
		} else {
			_selection.assign(1, _pressCell);
		}
		ShowText(context);
	}

	void TerrainTilesPanel::EndDrag(UI::Context& context) {
		if (!_dragging) {
			return;
		}
		_dragging = false;
		_suppressClick = true;
		const UI::Rect map = MapRect(context);
		const TileCoord a = CellAt(map, _pressAt);
		const TileCoord b = CellAt(map, _dragTo);
		if (!_pressCtrl) {
			_selection.clear();
		}
		for (i32 z = std::min(a.z, b.z); z <= std::max(a.z, b.z); ++z) {
			for (i32 x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x) {
				const TileCoord cell{x, z};
				if (IsTile(cell) || IsFrontier(cell)) {
					_selection.push_back(cell);
				}
			}
		}
		std::sort(_selection.begin(), _selection.end(), Before);
		_selection.erase(std::unique(_selection.begin(), _selection.end(), Same), _selection.end());
		ShowText(context);
	}

	void TerrainTilesPanel::FrameCells(std::span<const TileCoord> cells) {
		Terrain* terrain = Followed();
		if (!terrain || cells.empty() || !(_tileSize > 0.0f)) {
			return;
		}
		Vec3 low(std::numeric_limits<f32>::max());
		Vec3 high(std::numeric_limits<f32>::lowest());
		for (const TileCoord& cell : cells) {
			f32 bottom = _origin.y;
			f32 top = _origin.y;
			for (const TileShade& shade : _shades) {
				if (Same(shade.coord, cell)) {
					bottom = shade.low;
					top = shade.high;
				}
			}
			low = Vec3(std::min(low.x, _origin.x + static_cast<f32>(cell.x) * _tileSize), std::min(low.y, bottom),
					   std::min(low.z, _origin.z + static_cast<f32>(cell.z) * _tileSize));
			high = Vec3(std::max(high.x, _origin.x + static_cast<f32>(cell.x + 1) * _tileSize), std::max(high.y, top),
						std::max(high.z, _origin.z + static_cast<f32>(cell.z + 1) * _tileSize));
		}
		SceneViewTools::RequestFrame(AABB(low, high));
	}

	void TerrainTilesPanel::OpenMenu(UI::Context& context) {
		Terrain* terrain = Followed();
		if (!terrain) {
			return;
		}
		const TileCoord cell = CellAt(MapRect(context), context.GetPointerPosition(_map));
		if (!Contains(_selection, cell) && (IsTile(cell) || IsFrontier(cell))) {
			_selection.assign(1, cell);
		}
		Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
		Vector<TileCoord> empty{GetMemoryResource(MemTag::Editor)};
		SplitSelection(tiles, empty);
		const u64 id = terrain->GetInstanceId();
		UI::Context* contextPtr = &context;
		Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
		const auto add = [&items](std::string_view label, bool enabled, bool separator, std::function<void()> onSelect) {
			UI::Widgets::MenuItem& item = items.emplace_back();
			item.label = str(label);
			item.enabled = enabled;
			item.separatorBefore = separator;
			item.onSelect = std::move(onSelect);
		};
		add("Add Tiles", !empty.empty(), false, [id, empty]() {
			if (Terrain* live = TerrainById(id)) {
				AddTiles(*live, empty, GetSettings().tilesFillFromNeighbors);
			}
		});
		add("Remove...", !tiles.empty() && tiles.size() < _tiles.size(), false, [contextPtr, id, tiles]() { AskRemoveTiles(*contextPtr, id, tiles); });
		add("Fill From Neighbors", !tiles.empty(), true, [id, tiles]() {
			if (Terrain* live = TerrainById(id)) {
				FillFromNeighbors(*live, tiles);
			}
		});
		add("Flatten", !tiles.empty(), false, [id, tiles]() {
			Terrain* live = TerrainById(id);
			const TerrainAsset* asset = live ? live->GetAsset().Get() : nullptr;
			if (asset) {
				const TerrainEditorSettings& settings = GetSettings();
				TerrainImpl::TerrainGrid grid;
				grid.spacing = asset->spacing;
				grid.heightBase = asset->heightBase;
				grid.heightStep = asset->heightStep;
				grid.tilePages = asset->tilePages;
				FlattenTiles(*live, tiles, TerrainTools::TargetSteps(grid, settings.setHeightHeight, OriginOf(*live).y, settings.setHeightSpace == TerrainHeightSpace::Local));
			}
		});
		add("Mass Place Trees...", !tiles.empty(), true, [contextPtr, id, tiles]() { OpenMassPlace(*contextPtr, id, tiles); });
		add("Import Heights...", true, true, [contextPtr, id, tiles]() { OpenImportHeights(*contextPtr, id, tiles); });
		add("Export Heights...", true, false, [contextPtr, id, tiles]() { OpenExportHeights(*contextPtr, id, tiles); });
		add("Import Weights...", !tiles.empty(), false, [contextPtr, id, tiles]() { OpenImportWeights(*contextPtr, id, tiles); });
		add("Export Weights...", true, false, [contextPtr, id, tiles]() { OpenExportWeights(*contextPtr, id, tiles); });
		add("Frame In Scene View", !_selection.empty(), true, [this]() { FrameCells(_selection); });
		UI::Widgets::OpenMenu(context, context.GetPointerPosition(), items, UISystem::GetDefaultFont(), TextPx());
	}

	void TerrainTilesPanel::Zoom(UI::Context& context, f32 notches) {
		if (cellPx <= 0.0f) {
			return;
		}
		const UI::Rect map = MapRect(context);
		const Vec2 point = context.GetPointerPosition(_map);
		const f32 offsetX = point.x - (map.x + map.w * 0.5f);
		const f32 offsetY = point.y - (map.y + map.h * 0.5f);
		const f32 tileX = viewX + offsetX / cellPx;
		const f32 tileZ = viewZ - offsetY / cellPx;
		cellPx = std::clamp(cellPx * std::pow(ZOOM_STEP, notches), MIN_CELL_PX, MAX_CELL_PX);
		viewX = tileX - offsetX / cellPx;
		viewZ = tileZ + offsetY / cellPx;
	}

	void TerrainTilesPanel::Pan(Vec2 deltaPx) {
		if (cellPx > 0.0f) {
			viewX -= deltaPx.x / cellPx;
			viewZ += deltaPx.y / cellPx;
		}
	}

	void TerrainTilesPanel::OnBuildContent(UI::Context& context, UI::ElementHandle root) {
		UI::Style rootStyle;
		rootStyle.flexDirection = UI::FlexDirection::Column;
		rootStyle.width = UI::Length::Percent(1.0f);
		rootStyle.height = UI::Length::Percent(1.0f);
		context.SetStyle(root, rootStyle);

		UI::ElementHandle bar = context.CreateElement();
		context.AppendChild(root, bar);
		UI::Style barStyle;
		barStyle.flexDirection = UI::FlexDirection::Row;
		barStyle.alignItems = UI::Align::Center;
		barStyle.flexShrink = 0.0f;
		barStyle.padding = {6.0f, 4.0f, 6.0f, 4.0f};
		barStyle.background = UI::Brush::SolidColor(EditorTheme::GetColor(ColorToken::HeaderFill));
		context.SetStyle(bar, barStyle);
		_title = context.CreateElement();
		context.AppendChild(bar, _title);
		context.AddClass(_title, TitleClass);
		context.SetHoverable(_title, false);
		context.SetText(_title, UISystem::GetDefaultFont(), TextPx(), EditorTheme::GetColor(ColorToken::TextStrong), "");
		UI::Widgets::Spacer(context, bar);
		UI::Widgets::ButtonDesc fit;
		fit.label = "Fit";
		fit.font = UISystem::GetDefaultFont();
		fit.fontSizePx = EditorTheme::GetMetric(MetricToken::FontSmall);
		fit.onClick = [this]() {
			if (UI::Context* c = GetPanelContext()) {
				Fit(*c);
			}
		};
		context.SetTooltip(UI::Widgets::Button(context, bar, fit), "Show each tile of the terrain");

		_map = context.CreateElement();
		context.AppendChild(root, _map);
		context.AddClass(_map, MapClass);
		UI::Style mapStyle;
		mapStyle.flexGrow = 1.0f;
		mapStyle.minHeight = UI::Length::Pixel(0.0f);
		mapStyle.overflow = UI::Overflow::Hidden;
		context.SetStyle(_map, mapStyle);
		context.SetFocusable(_map, true);
		UI::Context* contextPtr = &context;
		UI::ElementEvents& events = context.Events(_map);
		events.customDraw = [this](UI::Context& c, UI::ElementHandle, UI::PaintScope& paint) { Paint(c, paint); };
		events.onMouseDown = [this, contextPtr]() { Press(*contextPtr); };
		events.onPressDrag = [this](Vec2 point) {
			_dragTo = point;
			if (!_dragging && std::hypot(point.x - _pressAt.x, point.y - _pressAt.y) > DRAG_START_PX) {
				_dragging = true;
			}
		};
		events.onPressEnd = [this, contextPtr]() { EndDrag(*contextPtr); };
		events.onClick = [this, contextPtr]() { Click(*contextPtr); };
		events.onDoubleClick = [this]() {
			const TileCoord cell = _pressCell;
			if (IsTile(cell)) {
				FrameCells({&cell, 1});
			}
		};
		events.onRightClick = [this, contextPtr]() { OpenMenu(*contextPtr); };
		events.onWheel = [this, contextPtr](Vec2 notches) {
			Zoom(*contextPtr, notches.y);
			return true;
		};
		events.onMiddleDrag = [this](Vec2 deltaPx) { Pan(deltaPx); };
		context.SetTooltip(_map, "Wheel to zoom, middle button to pan, double click to frame the tile in the Scene View");

		_status = context.CreateElement();
		context.AppendChild(root, _status);
		context.AddClass(_status, StatusClass);
		UI::Style statusStyle;
		statusStyle.flexShrink = 0.0f;
		statusStyle.padding = {6.0f, 3.0f, 6.0f, 3.0f};
		context.SetStyle(_status, statusStyle);
		context.SetHoverable(_status, false);
		context.SetText(_status, UISystem::GetDefaultFont(), EditorTheme::GetMetric(MetricToken::FontSmall), EditorTheme::GetColor(ColorToken::TextDim), "");
		ShowText(context);
	}

	void OpenTerrainTiles(u64 terrain) {
		const TypeInfo* type = TerrainTilesPanel::GetReflectType();
		Vector<Handle<EditorPanel>> open{GetMemoryResource(MemTag::Editor)};
		PanelManager::GetOpenPanels(open);
		Handle<EditorPanel> panel;
		for (const Handle<EditorPanel>& candidate : open) {
			if (candidate.Get() && candidate.Get()->GetType() == type) {
				panel = candidate;
				break;
			}
		}
		if (panel.IsValid()) {
			PanelManager::FocusPanel(panel);
		} else {
			panel = PanelManager::OpenPanel(type);
		}
		if (EditorPanel* live = panel.Get()) {
			static_cast<TerrainTilesPanel*>(live)->Follow(terrain);
		}
	}

} // namespace Shalltear::TerrainEditor

SLT_REGISTER_TYPE(Shalltear::TerrainEditor::TerrainTilesPanel)
