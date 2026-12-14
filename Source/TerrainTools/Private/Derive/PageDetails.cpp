#include "Derive/PageDetails.h"

#include "Derive/PageTextures.h"
#include "Edit/HotTiles.h"
#include "Sources/TileReader.h"

#include <algorithm>
#include <cstring>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	using TerrainImpl::PAGE_CELLS;
	using TerrainImpl::PageDetailPlane;
	using TerrainImpl::PageKey;
	using TerrainImpl::PageTree;
	using TerrainImpl::TerrainGrid;

	bool ReadPageDetails(TileReader& reader, PageKey key, Vector<PageDetailPlane>& out, str& outError) {
		out.clear();
		if (key.level != 0) {
			return true;
		}
		SampleRect rect;
		rect.firstX = key.x * static_cast<i32>(PAGE_CELLS);
		rect.firstZ = key.z * static_cast<i32>(PAGE_CELLS);
		rect.lastX = rect.firstX + static_cast<i32>(PAGE_CELLS);
		rect.lastZ = rect.firstZ + static_cast<i32>(PAGE_CELLS);
		Vector<u16> kinds{GetMemoryResource(MemTag::Editor)};
		if (!reader.ListDetailKinds(rect, kinds, outError)) {
			return false;
		}
		if (kinds.empty()) {
			return true;
		}
		Grid<u8> holes;
		if (!reader.ReadPlane(rect, HOLE_PLANE, holes, outError)) {
			return false;
		}
		for (const u16 kind : kinds) {
			Grid<u8> values;
			if (!reader.ReadPlane(rect, static_cast<u16>(DETAIL_PLANE | kind), values, outError)) {
				return false;
			}
			for (size_t at = 0; at < values.values.size() && at < holes.values.size(); ++at) {
				values.values[at] = holes.values[at] != 0 ? u8{0} : values.values[at];
			}
			if (std::all_of(values.values.begin(), values.values.end(), [](u8 value) { return value == 0; })) {
				continue;
			}
			PageDetailPlane& plane = out.emplace_back();
			plane.kind = kind;
			plane.density.assign(values.values.begin(), values.values.end());
		}
		return true;
	}

	namespace {

		void PageTreesOf(const DecodedTile& tile, const TerrainGrid& grid, i32 pageX, i32 pageZ, Vector<PageTree>& out) {
			const u32 side = TerrainImpl::TileSamples(grid.tilePages);
			const u32 cells = side - 1;
			if (tile.heights.size() != static_cast<size_t>(side) * side) {
				return;
			}
			const i32 lastPage = static_cast<i32>(grid.tilePages) - 1;
			for (const TileTree& tree : tile.trees) {
				const f64 cellX = (tree.x + 0.5) / 65536.0 * cells;
				const f64 cellZ = (tree.z + 0.5) / 65536.0 * cells;
				const u32 x0 = std::min(static_cast<u32>(cellX), cells - 1);
				const u32 z0 = std::min(static_cast<u32>(cellZ), cells - 1);
				if (std::min(static_cast<i32>(x0 / PAGE_CELLS), lastPage) != pageX || std::min(static_cast<i32>(z0 / PAGE_CELLS), lastPage) != pageZ) {
					continue;
				}
				const f64 fx = cellX - x0;
				const f64 fz = cellZ - z0;
				const size_t nearest = static_cast<size_t>(z0 + (fz >= 0.5 ? 1 : 0)) * side + x0 + (fx >= 0.5 ? 1 : 0);
				if (!tile.holes.empty() && tile.holes[nearest] != 0) {
					continue;
				}
				const auto at = [&](u32 x, u32 z) { return static_cast<f32>(tile.heights[static_cast<size_t>(z) * side + x]); };
				const f32 sample = TerrainImpl::CellHeight(at(x0, z0), at(x0 + 1, z0), at(x0, z0 + 1), at(x0 + 1, z0 + 1), static_cast<f32>(fx), static_cast<f32>(fz));
				PageTree& placed = out.emplace_back();
				placed.kind = tree.kind;
				placed.x = tree.x;
				placed.z = tree.z;
				placed.angle = tree.angle;
				placed.width = tree.width;
				placed.height = tree.height;
				std::memcpy(placed.tint, tree.tint, sizeof(placed.tint));
				placed.y = grid.heightBase + sample * grid.heightStep;
			}
		}

	} // anonymous namespace

	bool ReadPageTrees(TileReader& reader, PageKey key, Vector<PageTree>& out, str& outError) {
		out.clear();
		if (key.level != 0) {
			return true;
		}
		const TerrainGrid& grid = reader.GetGrid();
		const i32 tilePages = static_cast<i32>(grid.tilePages);
		const i32 tileX = FloorDivide(key.x, tilePages);
		const i32 tileZ = FloorDivide(key.z, tilePages);
		if (!reader.Find(tileX, tileZ)) {
			return true;
		}
		const i32 pageX = key.x - tileX * tilePages;
		const i32 pageZ = key.z - tileZ * tilePages;
		if (HotTileSet* hot = reader.GetHot()) {
			std::shared_lock<std::shared_mutex> hotLock(hot->GetMutex());
			if (const DecodedTile* data = hot->FindDataLocked(tileX, tileZ)) {
				PageTreesOf(*data, grid, pageX, pageZ, out);
				return true;
			}
		}
		const std::shared_ptr<const DecodedTile> tile = reader.Get(tileX, tileZ, outError);
		if (!tile) {
			return false;
		}
		PageTreesOf(*tile, grid, pageX, pageZ, out);
		return true;
	}

} // namespace Shalltear::TerrainTools
