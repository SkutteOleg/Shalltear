#pragma once

#include "Pages/PageFormat.h"
#include "Tiles/TileFile.h"

#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr f32 MODEL_HEIGHT_BASE = -128.0f;
	inline constexpr f32 MODEL_HEIGHT_STEP = 1.0f / 64.0f;

	inline f64 ModelHeight(f64 x, f64 z, bool flat = false) {
		const f64 relief = flat ? 0.0 : std::abs(std::sin(x * 0.0011) * std::cos(z * 0.0009));
		f64 value = 400.0 * relief * relief;
		value += 45.0 * std::sin(x * 0.0057 + 1.3) * std::sin(z * 0.0049 + 0.4) * (0.2 + relief);
		value += 12.0 * std::sin(x * 0.021 + 2.1) * std::cos(z * 0.025 + 0.9) * (0.2 + relief);
		value += 3.0 * std::sin(x * 0.09) * std::sin(z * 0.11) * (0.1 + relief);
		value += 0.6 * std::sin(x * 0.4 + 0.7) * std::sin(z * 0.37) * (0.05 + relief);
		value += 0.15 * std::sin(x * 1.7) * std::sin(z * 1.9 + 0.2) * (0.05 + relief);
		return value;
	}

	inline TerrainImpl::TerrainGrid ModelGrid(u32 tilePages = 4) {
		TerrainImpl::TerrainGrid grid;
		grid.spacing = 1.0f;
		grid.heightBase = MODEL_HEIGHT_BASE;
		grid.heightStep = MODEL_HEIGHT_STEP;
		grid.tilePages = tilePages;
		return grid;
	}

	inline u16 ModelSample(const TerrainImpl::TerrainGrid& grid, i64 sampleX, i64 sampleZ, bool flat = false) {
		const f64 meters = ModelHeight(static_cast<f64>(sampleX) * grid.spacing, static_cast<f64>(sampleZ) * grid.spacing, flat);
		const f64 steps = std::round((meters - grid.heightBase) / grid.heightStep);
		return static_cast<u16>(std::clamp(steps, 0.0, 65535.0));
	}

	inline void FillModelTile(TerrainTools::TileData& tile, const TerrainImpl::TerrainGrid& grid, i32 tileX, i32 tileZ, bool flat = false) {
		TerrainTools::MakeFlatTile(tile, grid.tilePages, tileX, tileZ, 0);
		const u32 side = tile.GetSide();
		const i64 cells = static_cast<i64>(side) - 1;
		for (u32 z = 0; z < side; ++z) {
			for (u32 x = 0; x < side; ++x) {
				tile.heights[static_cast<size_t>(z) * side + x] = ModelSample(grid, tileX * cells + x, tileZ * cells + z, flat);
			}
		}
	}

	inline str TileFileName(i32 tileX, i32 tileZ) {
		return std::format("x{}_z{}.slterraintile", tileX, tileZ);
	}

	inline bool WriteModelTiles(const std::filesystem::path& folder, const TerrainImpl::TerrainGrid& grid, i32 half, str& outError) {
		std::filesystem::create_directories(folder);
		TerrainTools::TileData tile;
		for (i32 z = -half; z < half; ++z) {
			for (i32 x = -half; x < half; ++x) {
				FillModelTile(tile, grid, x, z);
				if (!TerrainTools::SaveTile(Path((folder / TileFileName(x, z)).generic_string()), tile, outError)) {
					return false;
				}
			}
		}
		return true;
	}

} // namespace TerrainTest
