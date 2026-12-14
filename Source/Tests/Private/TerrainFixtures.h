#pragma once

#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "Tiles/TileFile.h"

#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <vector>

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr f32 MODEL_HEIGHT_BASE = -128.0f;
	inline constexpr f32 MODEL_HEIGHT_STEP = 1.0f / 64.0f;

	struct ModelX {
		f64 relief = 0.0;
		f64 waves[5] = {};
	};

	struct ModelZ {
		f64 relief = 0.0;
		f64 waves[5] = {};
	};

	inline ModelX ModelFactorsX(f64 x) {
		return ModelX{std::sin(x * 0.0011),
					  {std::sin(x * 0.0057 + 1.3), std::sin(x * 0.021 + 2.1), std::sin(x * 0.09), std::sin(x * 0.4 + 0.7), std::sin(x * 1.7)}};
	}

	inline ModelZ ModelFactorsZ(f64 z) {
		return ModelZ{std::cos(z * 0.0009),
					  {std::sin(z * 0.0049 + 0.4), std::cos(z * 0.025 + 0.9), std::sin(z * 0.11), std::sin(z * 0.37), std::sin(z * 1.9 + 0.2)}};
	}

	inline f64 ModelCombine(const ModelX& x, const ModelZ& z, bool flat) {
		const f64 relief = flat ? 0.0 : std::abs(x.relief * z.relief);
		f64 value = 400.0 * relief * relief;
		value += 45.0 * x.waves[0] * z.waves[0] * (0.2 + relief);
		value += 12.0 * x.waves[1] * z.waves[1] * (0.2 + relief);
		value += 3.0 * x.waves[2] * z.waves[2] * (0.1 + relief);
		value += 0.6 * x.waves[3] * z.waves[3] * (0.05 + relief);
		value += 0.15 * x.waves[4] * z.waves[4] * (0.05 + relief);
		return value;
	}

	inline f64 ModelHeight(f64 x, f64 z, bool flat = false) {
		return ModelCombine(ModelFactorsX(x), ModelFactorsZ(z), flat);
	}

	inline TerrainImpl::TerrainGrid ModelGrid(u32 tilePages = 4) {
		TerrainImpl::TerrainGrid grid;
		grid.spacing = 1.0f;
		grid.heightBase = MODEL_HEIGHT_BASE;
		grid.heightStep = MODEL_HEIGHT_STEP;
		grid.tilePages = tilePages;
		return grid;
	}

	inline u16 Quantize(const TerrainImpl::TerrainGrid& grid, f64 meters) {
		const f64 steps = std::round((meters - grid.heightBase) / grid.heightStep);
		return static_cast<u16>(std::clamp(steps, 0.0, 65535.0));
	}

	inline u16 ModelSample(const TerrainImpl::TerrainGrid& grid, i64 sampleX, i64 sampleZ, bool flat = false) {
		return Quantize(grid, ModelHeight(static_cast<f64>(sampleX) * grid.spacing, static_cast<f64>(sampleZ) * grid.spacing, flat));
	}

	inline void FillModelTile(TerrainTools::TileData& tile, const TerrainImpl::TerrainGrid& grid, i32 tileX, i32 tileZ, bool flat = false) {
		TerrainTools::MakeFlatTile(tile, grid.tilePages, tileX, tileZ, 0);
		const u32 side = tile.GetSide();
		const i64 cells = static_cast<i64>(side) - 1;
		std::vector<ModelX> columns(side);
		for (u32 x = 0; x < side; ++x) {
			columns[x] = ModelFactorsX(static_cast<f64>(tileX * cells + x) * grid.spacing);
		}
		for (u32 z = 0; z < side; ++z) {
			const ModelZ row = ModelFactorsZ(static_cast<f64>(tileZ * cells + z) * grid.spacing);
			for (u32 x = 0; x < side; ++x) {
				tile.heights[static_cast<size_t>(z) * side + x] = Quantize(grid, ModelCombine(columns[x], row, flat));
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

	inline void FillModelPage(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, TerrainImpl::PageData& out, bool flat = false) {
		using namespace TerrainImpl;
		constexpr u32 SIDE = PAGE_SAMPLES;
		const i64 step = i64{1} << key.level;
		const i64 firstX = static_cast<i64>(key.x) * PAGE_CELLS * step;
		const i64 firstZ = static_cast<i64>(key.z) * PAGE_CELLS * step;
		std::vector<ModelX> columns(SIDE);
		for (u32 x = 0; x < SIDE; ++x) {
			columns[x] = ModelFactorsX(static_cast<f64>(firstX + x * step) * grid.spacing);
		}
		std::vector<f64> meters(PAGE_SAMPLE_COUNT);
		for (u32 z = 0; z < SIDE; ++z) {
			const ModelZ row = ModelFactorsZ(static_cast<f64>(firstZ + z * step) * grid.spacing);
			for (u32 x = 0; x < SIDE; ++x) {
				meters[static_cast<size_t>(z) * SIDE + x] = ModelCombine(columns[x], row, flat);
			}
		}

		out.key = key;
		out.flags = 0;
		std::fill(std::begin(out.palette), std::end(out.palette), NO_LAYER);
		out.palette[0] = 0;
		out.heights.resize(PAGE_SAMPLE_COUNT);
		for (size_t at = 0; at < PAGE_SAMPLE_COUNT; ++at) {
			out.heights[at] = Quantize(grid, meters[at]);
		}
		for (u32 depth = 0; depth < NODE_DEPTHS; ++depth) {
			const u32 count = 1u << depth;
			const u32 cells = PAGE_CELLS / count;
			const u32 stride = cells / PATCH_CELLS;
			for (u32 nz = 0; nz < count; ++nz) {
				for (u32 nx = 0; nx < count; ++nx) {
					f64 low = meters[static_cast<size_t>(nz * cells) * SIDE + nx * cells];
					f64 high = low;
					for (u32 j = 0; j <= PATCH_CELLS; ++j) {
						const f64* row = meters.data() + static_cast<size_t>(nz * cells + j * stride) * SIDE + nx * cells;
						for (u32 i = 0; i <= PATCH_CELLS; ++i) {
							low = std::min(low, row[i * stride]);
							high = std::max(high, row[i * stride]);
						}
					}
					PageNode& node = out.nodes[NodeIndex(depth, nx, nz)];
					node.lowest = static_cast<u16>(std::clamp(std::floor((low - grid.heightBase) / grid.heightStep), 0.0, 65535.0));
					node.highest = static_cast<u16>(std::clamp(std::ceil((high - grid.heightBase) / grid.heightStep), 0.0, 65535.0));
					node.error = 0;
				}
			}
		}
		if (key.level == 0) {
			out.surface.assign(static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS, u8{0});
		} else {
			out.surface.clear();
		}
	}

	class FunctionSource : public TerrainImpl::IPageSource {
	public:
		FunctionSource(const TerrainImpl::TerrainGrid& grid, i32 half, bool flat = false) : _grid(grid), _flat(flat) {
			for (i32 z = -half; z < half; ++z) {
				for (i32 x = -half; x < half; ++x) {
					_tiles.push_back(TerrainImpl::TileCoord{x, z});
				}
			}
		}

		const TerrainImpl::TerrainGrid& GetGrid() const override { return _grid; }
		std::span<const TerrainImpl::TileCoord> GetTiles() const override { return _tiles; }

		bool Read(TerrainImpl::PageKey key, TerrainImpl::PageData& out) override {
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_log.push_back(key);
				if (FailsLocked(key)) {
					return false;
				}
			}
			FillModelPage(_grid, key, out, _flat);
			return true;
		}

		u64 GetRevision(TerrainImpl::PageKey key) const override {
			(void)key;
			return _revision.load();
		}

		void FailTile(i32 x, i32 z) {
			std::lock_guard<std::mutex> lock(_mutex);
			_failing.push_back(TerrainImpl::TileCoord{x, z});
		}

		void HealTiles() {
			std::lock_guard<std::mutex> lock(_mutex);
			_failing.clear();
			_revision.fetch_add(1);
		}

		std::vector<TerrainImpl::PageKey> GetLog() const {
			std::lock_guard<std::mutex> lock(_mutex);
			return _log;
		}

		size_t GetReadCount() const {
			std::lock_guard<std::mutex> lock(_mutex);
			return _log.size();
		}
	private:
		bool FailsLocked(TerrainImpl::PageKey key) const {
			if (key.level >= TerrainImpl::TileLevelCount(_grid.tilePages)) {
				return false;
			}
			const i32 tiles = static_cast<i32>(_grid.tilePages);
			const i32 shift = static_cast<i32>(key.level);
			for (const TerrainImpl::TileCoord& tile : _failing) {
				const i64 firstX = static_cast<i64>(tile.x) * tiles;
				const i64 firstZ = static_cast<i64>(tile.z) * tiles;
				const i64 pageX = static_cast<i64>(key.x) << shift;
				const i64 pageZ = static_cast<i64>(key.z) << shift;
				const i64 pageSide = i64{1} << shift;
				if (pageX < firstX + tiles && firstX < pageX + pageSide && pageZ < firstZ + tiles && firstZ < pageZ + pageSide) {
					return true;
				}
			}
			return false;
		}

		TerrainImpl::TerrainGrid _grid;
		bool _flat = false;
		std::vector<TerrainImpl::TileCoord> _tiles;
		mutable std::mutex _mutex;
		std::vector<TerrainImpl::PageKey> _log;
		std::vector<TerrainImpl::TileCoord> _failing;
		std::atomic<u64> _revision{0};
	};

} // namespace TerrainTest
