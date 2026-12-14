#include "Shalltear/Terrain/TerrainEditing.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include "Details/DetailFormat.h"
#include "Edit/TerrainStroke.h"
#include "Tiles/TerrainTileOps.h"
#include "Tools/TerrainEditing.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainEditing {

	namespace {

		using TerrainEditor::PreparedTiles;
		using TerrainImpl::TileCoord;
		using TerrainTools::SampleRect;

		constexpr f32 MOST_STEPS = 65535.0f;

		bool Open(const Handle<TerrainAsset>& terrain, const RectI& samples, PreparedTiles& out, SampleRect& outRect) {
			TerrainAsset* asset = terrain.Get();
			if (!asset || samples.size.x <= 0 || samples.size.y <= 0) {
				return false;
			}
			outRect = SampleRect{samples.Left(), samples.Top(), samples.Right() - 1, samples.Bottom() - 1};
			return TerrainEditor::PrepareTiles(*asset, out);
		}

		size_t CountOf(const RectI& samples) {
			return static_cast<size_t>(samples.size.x) * static_cast<size_t>(samples.size.y);
		}

		bool ReadPlane(const Handle<TerrainAsset>& terrain, u16 plane, const RectI& samples, Vector<u8>& out) {
			PreparedTiles tiles;
			SampleRect rect;
			if (!Open(terrain, samples, tiles, rect)) {
				return false;
			}
			TerrainTools::Grid<u8> values;
			str error;
			if (!tiles.reader->ReadPlane(rect, plane, values, error)) {
				SLT_LOG_WARN("Terrain", "'{}' can't be read: {}", tiles.asset->virtualPath, error);
				return false;
			}
			out.assign(values.values.begin(), values.values.end());
			return true;
		}

		bool Covered(const PreparedTiles& tiles, const SampleRect& rect) {
			const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * tiles.asset->tilePages);
			return std::any_of(tiles.reader->GetCoords().begin(), tiles.reader->GetCoords().end(), [&rect, cells](const TileCoord& tile) {
				return tile.x * cells <= rect.lastX && (tile.x + 1) * cells >= rect.firstX && tile.z * cells <= rect.lastZ && (tile.z + 1) * cells >= rect.firstZ;
			});
		}

		bool Push(PreparedTiles& tiles, TerrainTools::TerrainStroke& stroke, bool assigned, std::string_view label) {
			if (!assigned) {
				if (stroke.HitLimit()) {
					SLT_LOG_WARN("Terrain", "{} terrain tiles have unsaved edits (the Unsaved Tiles Limit). Save them to edit more tiles",
								 TerrainTools::CountDirtyHotTiles());
				}
				return false;
			}
			TerrainEditor::PushStroke(tiles.hot, std::move(stroke.GetUndo()), label);
			TerrainEditor::MarkHeatedDirty(*tiles.hot);
			return true;
		}

		TerrainTools::Grid<u8> GridOf(const SampleRect& rect, std::span<const u8> values) {
			TerrainTools::Grid<u8> grid;
			grid.Reset(rect.firstX, rect.firstZ, static_cast<u32>(rect.lastX - rect.firstX + 1), static_cast<u32>(rect.lastZ - rect.firstZ + 1));
			grid.values.assign(values.begin(), values.end());
			return grid;
		}

	} // anonymous namespace

	bool GetHeights(const Handle<TerrainAsset>& terrain, const RectI& samples, Vector<f32>& outMeters) {
		PreparedTiles tiles;
		SampleRect rect;
		if (!Open(terrain, samples, tiles, rect)) {
			return false;
		}
		TerrainTools::Grid<u16> values;
		str error;
		if (!tiles.reader->ReadHeights(rect, values, error)) {
			SLT_LOG_WARN("Terrain", "'{}' can't be read: {}", tiles.asset->virtualPath, error);
			return false;
		}
		const TerrainAsset& asset = *tiles.asset;
		outMeters.resize(values.values.size());
		for (size_t at = 0; at < values.values.size(); ++at) {
			outMeters[at] = asset.heightBase + static_cast<f32>(values.values[at]) * asset.heightStep;
		}
		return true;
	}

	bool SetHeights(const Handle<TerrainAsset>& terrain, const RectI& samples, std::span<const f32> meters) {
		PreparedTiles tiles;
		SampleRect rect;
		if (meters.size() != CountOf(samples) || !Open(terrain, samples, tiles, rect) || !Covered(tiles, rect)) {
			return false;
		}
		const TerrainAsset& asset = *tiles.asset;
		TerrainTools::Grid<u16> values;
		values.Reset(rect.firstX, rect.firstZ, static_cast<u32>(samples.size.x), static_cast<u32>(samples.size.y));
		for (size_t at = 0; at < meters.size(); ++at) {
			const f32 steps = (meters[at] - asset.heightBase) / asset.heightStep;
			if (!std::isfinite(steps)) {
				return false;
			}
			values.values[at] = static_cast<u16>(std::lround(std::clamp(steps, 0.0f, MOST_STEPS)));
		}
		TerrainTools::TerrainStroke stroke(tiles.hot, *tiles.reader, TerrainTools::StrokeOperation::SetHeight, TerrainTools::StrokeBrush{});
		return Push(tiles, stroke, stroke.AssignHeights(values), "Set Heights");
	}

	bool GetWeights(const Handle<TerrainAsset>& terrain, u32 layer, const RectI& samples, Vector<u8>& outWeights) {
		const TerrainAsset* asset = terrain.Get();
		if (!asset || layer >= asset->layers.size()) {
			return false;
		}
		return ReadPlane(terrain, static_cast<u16>(layer), samples, outWeights);
	}

	bool SetWeights(const Handle<TerrainAsset>& terrain, u32 layer, const RectI& samples, std::span<const u8> weights) {
		const TerrainAsset* listed = terrain.Get();
		PreparedTiles tiles;
		SampleRect rect;
		if (!listed || layer >= listed->layers.size() || weights.size() != CountOf(samples) || !Open(terrain, samples, tiles, rect) ||
			!Covered(tiles, rect)) {
			return false;
		}
		const u16 layers[] = {static_cast<u16>(layer)};
		TerrainTools::TerrainStroke stroke(tiles.hot, *tiles.reader, TerrainTools::StrokeOperation::PaintLayer, TerrainTools::StrokeBrush{});
		return Push(tiles, stroke, stroke.AssignWeights(layers, GridOf(rect, weights)), "Set Weights");
	}

	bool GetHoles(const Handle<TerrainAsset>& terrain, const RectI& samples, Vector<u8>& outHoles) {
		return ReadPlane(terrain, TerrainTools::HOLE_PLANE, samples, outHoles);
	}

	bool SetHoles(const Handle<TerrainAsset>& terrain, const RectI& samples, std::span<const u8> holes) {
		PreparedTiles tiles;
		SampleRect rect;
		if (holes.size() != CountOf(samples) || !Open(terrain, samples, tiles, rect) || !Covered(tiles, rect)) {
			return false;
		}
		TerrainTools::TerrainStroke stroke(tiles.hot, *tiles.reader, TerrainTools::StrokeOperation::PaintHoles, TerrainTools::StrokeBrush{});
		return Push(tiles, stroke, stroke.AssignHoles(GridOf(rect, holes)), "Set Holes");
	}

	bool GetDetailDensity(const Handle<TerrainAsset>& terrain, u32 detail, const RectI& samples, Vector<u8>& outDensity) {
		const TerrainAsset* asset = terrain.Get();
		if (!asset || detail >= asset->details.size() || detail >= TerrainImpl::MAX_DETAIL_KINDS) {
			return false;
		}
		return ReadPlane(terrain, static_cast<u16>(TerrainTools::DETAIL_PLANE | detail), samples, outDensity);
	}

	bool SetDetailDensity(const Handle<TerrainAsset>& terrain, u32 detail, const RectI& samples, std::span<const u8> density) {
		const TerrainAsset* listed = terrain.Get();
		PreparedTiles tiles;
		SampleRect rect;
		if (!listed || detail >= listed->details.size() || detail >= TerrainImpl::MAX_DETAIL_KINDS || density.size() != CountOf(samples) ||
			!Open(terrain, samples, tiles, rect) || !Covered(tiles, rect)) {
			return false;
		}
		TerrainTools::TerrainStroke stroke(tiles.hot, *tiles.reader, TerrainTools::StrokeOperation::PaintDetail, TerrainTools::StrokeBrush{});
		return Push(tiles, stroke, stroke.AssignDetails(static_cast<u16>(detail), GridOf(rect, density)), "Set Detail Density");
	}

	bool AddTile(const Handle<TerrainAsset>& terrain, i32 x, i32 z) {
		TerrainAsset* asset = terrain.Get();
		const TileCoord cell{x, z};
		return asset && TerrainEditor::AddTiles(*asset, std::span<const TileCoord>(&cell, 1), true) == 1;
	}

	bool RemoveTile(const Handle<TerrainAsset>& terrain, i32 x, i32 z) {
		TerrainAsset* asset = terrain.Get();
		const TileCoord tile{x, z};
		return asset && TerrainEditor::RemoveTiles(*asset, std::span<const TileCoord>(&tile, 1)) == 1;
	}

	void BeginEdit(std::string_view label) {
		UndoSystem::BeginGroup(label);
	}

	void EndEdit() {
		UndoSystem::EndGroup();
	}

} // namespace Shalltear::TerrainEditing
