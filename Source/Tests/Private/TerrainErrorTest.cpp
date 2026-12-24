#include "TestsPCH.h"

#include "TerrainFixtures.h"

#include "Derive/Derive.h"

#include <algorithm>
#include <cmath>

using namespace Shalltear;
using namespace TerrainTest;

TEST(TerrainErrorTest, StoredErrorBoundsTheSurface) {
	const TerrainImpl::TerrainGrid grid = ModelGrid(1);
	const i32 places[3][2] = {{0, 0}, {2, -1}, {-3, 4}};
	TerrainTools::TileData tile;
	TerrainTools::TilePatches patches;
	u32 checked = 0;
	for (const auto& place : places) {
		FillModelTile(tile, grid, place[0], place[1]);
		TerrainTools::DeriveTilePatches(tile.heights, 1, patches);
		const u32 side = tile.GetSide();
		const u32 finest = (side - 1) / TerrainImpl::PATCH_CELLS;
		for (u32 level = 1; level < patches.levelCount; ++level) {
			const u32 count = finest >> level;
			const u32 step = 1u << level;
			for (u32 pz = 0; pz < count; ++pz) {
				for (u32 px = 0; px < count; ++px) {
					f32 measured = 0.0f;
					for (u32 cz = 0; cz < TerrainImpl::PATCH_CELLS; ++cz) {
						for (u32 cx = 0; cx < TerrainImpl::PATCH_CELLS; ++cx) {
							const u32 x0 = (px * TerrainImpl::PATCH_CELLS + cx) * step;
							const u32 z0 = (pz * TerrainImpl::PATCH_CELLS + cz) * step;
							const auto at = [&](u32 x, u32 z) { return static_cast<f32>(tile.heights[static_cast<size_t>(z) * side + x]); };
							const f32 h00 = at(x0, z0);
							const f32 h10 = at(x0 + step, z0);
							const f32 h01 = at(x0, z0 + step);
							const f32 h11 = at(x0 + step, z0 + step);
							for (u32 sz = 0; sz <= step; ++sz) {
								for (u32 sx = 0; sx <= step; ++sx) {
									const f32 surface = TerrainImpl::CellHeight(h00, h10, h01, h11, static_cast<f32>(sx) / static_cast<f32>(step),
																				static_cast<f32>(sz) / static_cast<f32>(step));
									measured = std::max(measured, std::abs(surface - at(x0 + sx, z0 + sz)));
								}
							}
						}
					}
					const TerrainImpl::PageNode& node = patches.levels[level][static_cast<size_t>(pz) * count + px];
					EXPECT_GE(static_cast<f32>(node.error) + 1e-3f, measured) << "level " << level << " patch " << px << ", " << pz;
					EXPECT_LT(static_cast<f32>(node.error), measured + 2.0f) << "level " << level << " patch " << px << ", " << pz;
					++checked;
				}
			}
		}
	}
	EXPECT_EQ(checked, 3u * (16u + 4u + 1u));
}
