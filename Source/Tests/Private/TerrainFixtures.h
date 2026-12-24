#pragma once

#include "Derive/PageTextures.h"
#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "Sources/TileReader.h"
#include "Tiles/TileFile.h"

#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace TerrainTest {

	using namespace Shalltear;

	inline constexpr f32 MODEL_HEIGHT_BASE = -128.0f;
	inline constexpr f32 MODEL_HEIGHT_STEP = 1.0f / 64.0f;

	enum class Shape : u8 {
		Model,
		Rolling,
		Level,
		Ridge,
		Slope,
		Cliff,
	};

	struct ModelX {
		f64 at = 0.0;
		f64 relief = 0.0;
		f64 waves[5] = {};
	};

	struct ModelZ {
		f64 at = 0.0;
		f64 relief = 0.0;
		f64 waves[5] = {};
	};

	inline ModelX ModelFactorsX(f64 x) {
		return ModelX{x, std::sin(x * 0.0011), {std::sin(x * 0.0057 + 1.3), std::sin(x * 0.021 + 2.1), std::sin(x * 0.09), std::sin(x * 0.4 + 0.7), std::sin(x * 1.7)}};
	}

	inline ModelZ ModelFactorsZ(f64 z) {
		return ModelZ{z, std::cos(z * 0.0009), {std::sin(z * 0.0049 + 0.4), std::cos(z * 0.025 + 0.9), std::sin(z * 0.11), std::sin(z * 0.37), std::sin(z * 1.9 + 0.2)}};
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

	inline f64 ShapeHeight(Shape shape, const ModelX& x, const ModelZ& z) {
		switch (shape) {
		case Shape::Rolling:
			return ModelCombine(x, z, true);
		case Shape::Level:
			return 0.0;
		case Shape::Ridge: {
			const f64 across = x.at / 20.0;
			return 40.0 * std::exp(-across * across);
		}
		case Shape::Slope:
			return 0.3 * x.at + 0.15 * z.at;
		case Shape::Cliff:
			return 40.0 / (1.0 + std::exp(-(x.at - 100.0) / 0.8));
		case Shape::Model:
			break;
		}
		return ModelCombine(x, z, false);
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

	inline void AddModelPlanes(TerrainTools::TileData& tile, i32 tileX, i32 tileZ) {
		const u32 side = tile.GetSide();
		const i64 cells = static_cast<i64>(side) - 1;
		tile.weights.clear();
		for (u16 layer = 0; layer < 3; ++layer) {
			tile.weights.push_back(TerrainTools::TileLayerWeights{layer, Vector<u8>(static_cast<size_t>(side) * side, u8{0}, GetMemoryResource(MemTag::Editor))});
		}
		tile.holes.assign(static_cast<size_t>(side) * side, u8{0});
		bool holes = false;
		for (u32 z = 0; z < side; ++z) {
			for (u32 x = 0; x < side; ++x) {
				const f64 sampleX = static_cast<f64>(tileX * cells + x);
				const f64 sampleZ = static_cast<f64>(tileZ * cells + z);
				const i32 second = static_cast<i32>(std::lround(127.5 + 110.0 * std::sin(sampleX * 0.05) * std::cos(sampleZ * 0.037)));
				const i32 third = sampleX > 600.0 && sampleX < 760.0 ? 60 : 0;
				const size_t at = static_cast<size_t>(z) * side + x;
				tile.weights[1].weights[at] = static_cast<u8>(second);
				tile.weights[0].weights[at] = static_cast<u8>(255 - second - std::min(third, 255 - second));
				tile.weights[2].weights[at] = static_cast<u8>(std::min(third, 255 - second));
				const bool hole = sampleX >= 1300.0 && sampleX <= 1340.0 && sampleZ >= 1300.0 && sampleZ <= 1340.0;
				tile.holes[at] = hole ? 255 : 0;
				holes = holes || hole;
			}
		}
		if (!holes) {
			tile.holes.clear();
		}
	}

	inline str TileFileName(i32 tileX, i32 tileZ) {
		return std::format("x{}_z{}.slterraintile", tileX, tileZ);
	}

	inline std::filesystem::path MakeTerrainScratch(const char* name) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		std::filesystem::path root = std::filesystem::temp_directory_path() /
									 (str("shalltear_") + name + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		std::filesystem::create_directories(root);
		return root;
	}

	inline Vector<TerrainTools::TileFile> WriteTileFiles(const std::filesystem::path& folder, const TerrainImpl::TerrainGrid& grid, i32 firstX, i32 firstZ,
														 i32 countX, i32 countZ, bool planes = false) {
		std::filesystem::create_directories(folder);
		Vector<TerrainTools::TileFile> files{GetMemoryResource(MemTag::Scene)};
		TerrainTools::TileData tile;
		str error;
		for (i32 z = firstZ; z < firstZ + countZ; ++z) {
			for (i32 x = firstX; x < firstX + countX; ++x) {
				FillModelTile(tile, grid, x, z);
				if (planes) {
					AddModelPlanes(tile, x, z);
				}
				const std::filesystem::path path = folder / TileFileName(x, z);
				if (!TerrainTools::SaveTile(Path(path.generic_string()), tile, error)) {
					files.clear();
					return files;
				}
				files.push_back(TerrainTools::TileFile{x, z, Path(path.generic_string())});
			}
		}
		return files;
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

	enum class NodeForm : u8 {
		Bounds,
		Model,
	};

	inline void FillModelNodes(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, TerrainImpl::PageData& out, Shape shape) {
		using namespace TerrainImpl;
		constexpr u32 DENSE = PATCH_CELLS * 4 + 1;
		const f64 pageSize = static_cast<f64>(PAGE_CELLS) * std::ldexp(1.0, key.level) * grid.spacing;
		std::vector<ModelX> columns(DENSE);
		std::vector<ModelZ> rows(DENSE);
		std::vector<f64> truth(static_cast<size_t>(DENSE) * DENSE);
		for (u32 depth = 0; depth < NODE_DEPTHS; ++depth) {
			const u32 level = key.level + NODE_DEPTHS - 1 - depth;
			const u32 count = 1u << depth;
			const f64 nodeSize = pageSize / static_cast<f64>(count);
			const f64 denseStep = nodeSize / static_cast<f64>(DENSE - 1);
			for (u32 nz = 0; nz < count; ++nz) {
				for (u32 nx = 0; nx < count; ++nx) {
					const f64 x0 = static_cast<f64>(key.x) * pageSize + nx * nodeSize;
					const f64 z0 = static_cast<f64>(key.z) * pageSize + nz * nodeSize;
					for (u32 at = 0; at < DENSE; ++at) {
						columns[at] = ModelFactorsX(x0 + at * denseStep);
						rows[at] = ModelFactorsZ(z0 + at * denseStep);
					}
					for (u32 z = 0; z < DENSE; ++z) {
						for (u32 x = 0; x < DENSE; ++x) {
							truth[static_cast<size_t>(z) * DENSE + x] = ShapeHeight(shape, columns[x], rows[z]);
						}
					}
					const auto at = [&](u32 x, u32 z) { return truth[static_cast<size_t>(z) * DENSE + x]; };
					f64 low = at(0, 0);
					f64 high = low;
					f64 error = 0.0;
					for (u32 j = 0; j < DENSE; ++j) {
						for (u32 i = 0; i < DENSE; ++i) {
							const bool onCoarse = i % 4 == 0 && j % 4 == 0;
							if (level == 0 && !onCoarse) {
								continue;
							}
							const f64 value = at(i, j);
							low = std::min(low, value);
							high = std::max(high, value);
							if (level == 0) {
								continue;
							}
							const u32 ci = std::min(i / 4, PATCH_CELLS - 1);
							const u32 cj = std::min(j / 4, PATCH_CELLS - 1);
							const f64 ti = (static_cast<f64>(i) - ci * 4.0) / 4.0;
							const f64 tj = (static_cast<f64>(j) - cj * 4.0) / 4.0;
							const f64 a = at(ci * 4, cj * 4);
							const f64 b = at((ci + 1) * 4, cj * 4);
							const f64 c = at(ci * 4, (cj + 1) * 4);
							const f64 d = at((ci + 1) * 4, (cj + 1) * 4);
							const f64 surface = (a * (1.0 - ti) + b * ti) * (1.0 - tj) + (c * (1.0 - ti) + d * ti) * tj;
							error = std::max(error, std::abs(surface - value));
						}
					}
					PageNode& node = out.nodes[NodeIndex(depth, nx, nz)];
					node.lowest = static_cast<u16>(std::clamp(std::floor((low - grid.heightBase) / grid.heightStep), 0.0, 65535.0));
					node.highest = static_cast<u16>(std::clamp(std::ceil((high - grid.heightBase) / grid.heightStep), 0.0, 65535.0));
					node.error = static_cast<u16>(std::clamp(std::ceil(error / grid.heightStep), 0.0, 65535.0));
				}
			}
		}
	}

	inline void FillModelPage(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, TerrainImpl::PageData& out, Shape shape = Shape::Model,
							  NodeForm form = NodeForm::Bounds) {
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
				meters[static_cast<size_t>(z) * SIDE + x] = ShapeHeight(shape, columns[x], row);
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
		for (u32 depth = 0; depth < NODE_DEPTHS && form == NodeForm::Bounds; ++depth) {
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
		if (form == NodeForm::Model) {
			FillModelNodes(grid, key, out, shape);
		}
		if (key.level == 0) {
			out.surface.assign(static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS, u8{0});
		} else {
			out.surface.clear();
		}
	}

	inline u8 EncodeNormalByte(f64 value) {
		return static_cast<u8>(std::lround(std::clamp(value * 0.5 + 0.5, 0.0, 1.0) * 255.0));
	}

	inline void FillModelNormals(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, Shape shape, f64 tilt, Vector<u8>& out) {
		using namespace TerrainImpl;
		const f64 cell = static_cast<f64>(grid.spacing) * std::ldexp(1.0, key.level);
		const f64 epsilon = 0.25 * static_cast<f64>(grid.spacing);
		std::vector<ModelX> columns[3];
		std::vector<ModelZ> rows[3];
		for (u32 at = 0; at < 3; ++at) {
			columns[at].resize(PAGE_TEXELS);
			rows[at].resize(PAGE_TEXELS);
		}
		for (u32 texel = 0; texel < PAGE_TEXELS; ++texel) {
			const f64 x = (static_cast<f64>(key.x) * PAGE_CELLS + texel - PAGE_BORDER) * cell;
			const f64 z = (static_cast<f64>(key.z) * PAGE_CELLS + texel - PAGE_BORDER) * cell;
			for (u32 at = 0; at < 3; ++at) {
				columns[at][texel] = ModelFactorsX(x + (static_cast<f64>(at) - 1.0) * epsilon);
				rows[at][texel] = ModelFactorsZ(z + (static_cast<f64>(at) - 1.0) * epsilon);
			}
		}
		const f64 lean = tilt * static_cast<f64>(key.level);
		Vector<u8> texels(static_cast<size_t>(PAGE_TEXELS) * PAGE_TEXELS * 2, u8{0}, GetMemoryResource(MemTag::Scene));
		for (u32 z = 0; z < PAGE_TEXELS; ++z) {
			for (u32 x = 0; x < PAGE_TEXELS; ++x) {
				const f64 dx = (ShapeHeight(shape, columns[2][x], rows[1][z]) - ShapeHeight(shape, columns[0][x], rows[1][z])) / (2.0 * epsilon);
				const f64 dz = (ShapeHeight(shape, columns[1][x], rows[2][z]) - ShapeHeight(shape, columns[1][x], rows[0][z])) / (2.0 * epsilon);
				f64 nx = -dx;
				f64 ny = 1.0;
				f64 nz = -dz;
				const f64 length = std::sqrt(nx * nx + ny * ny + nz * nz);
				nx = nx / length * std::cos(lean) + std::sin(lean);
				nz /= length;
				u8* to = texels.data() + (static_cast<size_t>(z) * PAGE_TEXELS + x) * 2;
				to[0] = EncodeNormalByte(nx);
				to[1] = EncodeNormalByte(nz);
			}
		}
		TerrainTools::BuildTextureChain(texels, 2, true, out);
	}

	using LayerWeights = std::function<f64(f64 x, f64 z, std::span<f64> weights)>;

	inline void FillModelWeights(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, const LayerWeights& layers, u32 layerCount,
								 TerrainImpl::PageData& out) {
		using namespace TerrainImpl;
		const u32 count = layers ? std::max(layerCount, 1u) : 1u;
		Vector<TerrainTools::Grid<u8>> planes(count, TerrainTools::Grid<u8>{}, GetMemoryResource(MemTag::Scene));
		for (TerrainTools::Grid<u8>& plane : planes) {
			TerrainTools::ResetPageTexels(key.level, key.x, key.z, 1, plane);
		}
		TerrainTools::Grid<u8> coverage;
		TerrainTools::ResetPageTexels(key.level, key.x, key.z, 1, coverage);
		const f64 cell = static_cast<f64>(grid.spacing) * std::ldexp(1.0, key.level);
		std::vector<f64> weights(count, 0.0);
		bool holes = false;
		const TerrainTools::Grid<u8>& shape = planes[0];
		for (u32 z = 0; z < shape.height; ++z) {
			for (u32 x = 0; x < shape.width; ++x) {
				const i32 sampleX = shape.x + static_cast<i32>(x);
				const i32 sampleZ = shape.z + static_cast<i32>(z);
				std::fill(weights.begin(), weights.end(), 0.0);
				f64 covered = 1.0;
				if (layers) {
					covered = layers(static_cast<f64>(sampleX) * cell, static_cast<f64>(sampleZ) * cell, weights);
				} else {
					weights[0] = 1.0;
				}
				for (u32 layer = 0; layer < count; ++layer) {
					*planes[layer].At(sampleX, sampleZ) = static_cast<u8>(std::lround(std::clamp(weights[layer], 0.0, 1.0) * 255.0));
				}
				const u8 value = static_cast<u8>(std::lround(std::clamp(covered, 0.0, 1.0) * 255.0));
				*coverage.At(sampleX, sampleZ) = value;
				holes = holes || value < 255;
			}
		}
		Vector<const TerrainTools::Grid<u8>*> pointers{GetMemoryResource(MemTag::Scene)};
		Vector<u16> ids{GetMemoryResource(MemTag::Scene)};
		for (u32 layer = 0; layer < count; ++layer) {
			pointers.push_back(&planes[layer]);
			ids.push_back(static_cast<u16>(layer));
		}
		const TerrainTools::Grid<u8> none;
		TerrainTools::PackPageWeights(pointers, ids, holes ? coverage : none, out);
	}

	inline void FillModelSurface(const TerrainImpl::TerrainGrid& grid, TerrainImpl::PageKey key, const LayerWeights& layers, u32 layerCount,
								 TerrainImpl::PageData& out) {
		using namespace TerrainImpl;
		const u32 count = std::max(layerCount, 1u);
		const i32 firstX = key.x * static_cast<i32>(PAGE_CELLS);
		const i32 firstZ = key.z * static_cast<i32>(PAGE_CELLS);
		Vector<TerrainTools::Grid<u8>> planes(count, TerrainTools::Grid<u8>{}, GetMemoryResource(MemTag::Scene));
		for (TerrainTools::Grid<u8>& plane : planes) {
			plane.Reset(firstX, firstZ, PAGE_SAMPLES, PAGE_SAMPLES, 1);
		}
		TerrainTools::Grid<u8> holes;
		holes.Reset(firstX, firstZ, PAGE_SAMPLES, PAGE_SAMPLES, 1);
		std::vector<f64> weights(count, 0.0);
		bool open = false;
		for (u32 z = 0; z < PAGE_SAMPLES; ++z) {
			for (u32 x = 0; x < PAGE_SAMPLES; ++x) {
				const i32 sampleX = firstX + static_cast<i32>(x);
				const i32 sampleZ = firstZ + static_cast<i32>(z);
				std::fill(weights.begin(), weights.end(), 0.0);
				const f64 covered = layers(static_cast<f64>(sampleX) * grid.spacing, static_cast<f64>(sampleZ) * grid.spacing, weights);
				for (u32 layer = 0; layer < count; ++layer) {
					*planes[layer].At(sampleX, sampleZ) = static_cast<u8>(std::lround(std::clamp(weights[layer], 0.0, 1.0) * 255.0));
				}
				const u8 hole = static_cast<u8>(255 - std::lround(std::clamp(covered, 0.0, 1.0) * 255.0));
				*holes.At(sampleX, sampleZ) = hole;
				open = open || hole > 0;
			}
		}
		Vector<const TerrainTools::Grid<u8>*> pointers{GetMemoryResource(MemTag::Scene)};
		Vector<u8> ids{GetMemoryResource(MemTag::Scene)};
		for (u32 layer = 0; layer < count; ++layer) {
			pointers.push_back(&planes[layer]);
			ids.push_back(static_cast<u8>(layer));
		}
		TerrainTools::Grid<u8> surface;
		surface.Reset(firstX, firstZ, PAGE_CELLS, PAGE_CELLS, 1);
		const TerrainTools::Grid<u8> none;
		TerrainTools::DeriveSurfaceMap(pointers, ids, open ? holes : none, surface);
		out.surface.assign(surface.values.begin(), surface.values.end());
	}

	struct FixtureTree {
		u16 kind = 0;
		f64 x = 0.0;
		f64 z = 0.0;
		f32 width = 1.0f;
		f32 height = 1.0f;
		f32 angle = 0.0f;
	};

	class FunctionSource : public TerrainImpl::IPageSource {
	public:
		FunctionSource(const TerrainImpl::TerrainGrid& grid, i32 half, Shape shape = Shape::Model, NodeForm form = NodeForm::Bounds)
			: _grid(grid), _shape(shape), _form(form) {
			for (i32 z = -half; z < half; ++z) {
				for (i32 x = -half; x < half; ++x) {
					_tiles.push_back(TerrainImpl::TileCoord{x, z});
				}
			}
		}

		const TerrainImpl::TerrainGrid& GetGrid() const override { return _grid; }
		std::span<const TerrainImpl::TileCoord> GetTiles() const override { return _tiles; }

		bool Read(TerrainImpl::PageKey key, TerrainImpl::PageData& out) override {
			const bool textures = _textures.load();
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_log.push_back(key);
				if (FailsLocked(key)) {
					return false;
				}
			}
			while (key.level == 0 && _stalled.load()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			FillModelPage(_grid, key, out, _shape, _form);
			if (_layers && key.level == 0) {
				FillModelSurface(_grid, key, _layers, _layerCount, out);
			}
			out.weights.clear();
			out.wide.clear();
			if (_normals) {
				FillModelNormals(_grid, key, _shape, _tilt, out.normals);
				if (_layers) {
					FillModelWeights(_grid, key, _layers, _layerCount, out);
				} else {
					out.weights = FullLayerWeights();
				}
			} else {
				out.normals.clear();
			}
			if (_wideLevel >= 0 && key.level == static_cast<u32>(_wideLevel)) {
				out.flags |= TerrainImpl::PAGE_FLAG_WIDE_WEIGHTS;
				out.wide.assign(TerrainImpl::PAGE_TEXTURE_BYTES, u8{64});
			}
			if (!textures) {
				out.normals.clear();
				out.weights.clear();
				out.wide.clear();
			}
			for (u32 depth = 0; depth < TerrainImpl::NODE_DEPTHS && _errorFactor != 1.0f; ++depth) {
				const u32 level = key.level + TerrainImpl::NODE_DEPTHS - 1 - depth;
				if (level < _scaledFirst || level > _scaledLast) {
					continue;
				}
				for (u32 at = TerrainImpl::NodeFirst(depth); at < TerrainImpl::NodeFirst(depth + 1); ++at) {
					out.nodes[at].error = static_cast<u16>(std::clamp(std::ceil(static_cast<f32>(out.nodes[at].error) * _errorFactor), 0.0f, 65535.0f));
				}
			}
			return true;
		}

		bool ReadDetails(TerrainImpl::PageKey key, Vector<TerrainImpl::PageDetailPlane>& out) override {
			out.clear();
			std::function<u8(u16, i64, i64)> density;
			u32 kinds = 0;
			{
				std::lock_guard<std::mutex> lock(_mutex);
				density = _detailDensity;
				kinds = _detailKinds;
			}
			if (!density || key.level != 0) {
				return true;
			}
			for (u32 kind = 0; kind < kinds; ++kind) {
				TerrainImpl::PageDetailPlane plane;
				plane.kind = static_cast<u16>(kind);
				plane.density.resize(TerrainImpl::PAGE_SAMPLE_COUNT);
				bool any = false;
				for (u32 z = 0; z < TerrainImpl::PAGE_SAMPLES; ++z) {
					for (u32 x = 0; x < TerrainImpl::PAGE_SAMPLES; ++x) {
						const i64 sampleX = static_cast<i64>(key.x) * TerrainImpl::PAGE_CELLS + x;
						const i64 sampleZ = static_cast<i64>(key.z) * TerrainImpl::PAGE_CELLS + z;
						const u8 value = density(plane.kind, sampleX, sampleZ);
						plane.density[static_cast<size_t>(z) * TerrainImpl::PAGE_SAMPLES + x] = value;
						any = any || value != 0;
					}
				}
				if (any) {
					out.push_back(std::move(plane));
				}
			}
			return true;
		}

		bool ReadTrees(TerrainImpl::PageKey key, Vector<TerrainImpl::PageTree>& out) override {
			out.clear();
			std::vector<FixtureTree> trees;
			{
				std::lock_guard<std::mutex> lock(_mutex);
				trees = _trees;
			}
			if (key.level != 0) {
				return true;
			}
			const f64 cells = static_cast<f64>(TerrainImpl::TileSamples(_grid.tilePages) - 1);
			const f64 tileSide = cells * _grid.spacing;
			for (const FixtureTree& tree : trees) {
				const f64 tileX = std::floor(tree.x / tileSide);
				const f64 tileZ = std::floor(tree.z / tileSide);
				const u16 placeX = static_cast<u16>(std::clamp(std::floor((tree.x / tileSide - tileX) * 65536.0), 0.0, 65535.0));
				const u16 placeZ = static_cast<u16>(std::clamp(std::floor((tree.z / tileSide - tileZ) * 65536.0), 0.0, 65535.0));
				const f64 cellX = (placeX + 0.5) / 65536.0 * cells;
				const f64 cellZ = (placeZ + 0.5) / 65536.0 * cells;
				const i64 pageX = static_cast<i64>(tileX) * _grid.tilePages + std::min<i64>(static_cast<i64>(cellX) / TerrainImpl::PAGE_CELLS, _grid.tilePages - 1);
				const i64 pageZ = static_cast<i64>(tileZ) * _grid.tilePages + std::min<i64>(static_cast<i64>(cellZ) / TerrainImpl::PAGE_CELLS, _grid.tilePages - 1);
				if (pageX != key.x || pageZ != key.z) {
					continue;
				}
				const f64 sampleX = tileX * cells + cellX;
				const f64 sampleZ = tileZ * cells + cellZ;
				const f64 x0 = std::floor(sampleX);
				const f64 z0 = std::floor(sampleZ);
				const auto steps = [&](f64 x, f64 z) {
					return static_cast<f32>(Quantize(_grid, ShapeHeight(_shape, ModelFactorsX(x * _grid.spacing), ModelFactorsZ(z * _grid.spacing))));
				};
				const f32 height = TerrainImpl::CellHeight(steps(x0, z0), steps(x0 + 1.0, z0), steps(x0, z0 + 1.0), steps(x0 + 1.0, z0 + 1.0),
														   static_cast<f32>(sampleX - x0), static_cast<f32>(sampleZ - z0));
				TerrainImpl::PageTree& placed = out.emplace_back();
				placed.kind = tree.kind;
				placed.x = placeX;
				placed.z = placeZ;
				placed.angle = static_cast<u8>(std::lround(tree.angle / 360.0f * 256.0f) & 255);
				placed.width = TerrainImpl::TreeScaleByte(tree.width);
				placed.height = TerrainImpl::TreeScaleByte(tree.height);
				placed.y = _grid.heightBase + height * _grid.heightStep;
			}
			return true;
		}

		void SetTrees(std::vector<FixtureTree> trees) {
			std::lock_guard<std::mutex> lock(_mutex);
			_trees = std::move(trees);
		}

		void SetDetails(std::function<u8(u16, i64, i64)> density, u32 kinds) {
			std::lock_guard<std::mutex> lock(_mutex);
			_detailDensity = std::move(density);
			_detailKinds = kinds;
		}

		void SetNormals(bool normals, f64 tiltPerLevel) {
			_normals = normals;
			_tilt = tiltPerLevel;
		}

		void SetWideLevel(i32 level) { _wideLevel = level; }

		void WantTextures(bool wanted) override { _textures.store(wanted); }

		void StallLevelZero(bool stalled) { _stalled.store(stalled); }

		void DropTile(i32 x, i32 z) {
			std::erase_if(_tiles, [x, z](const TerrainImpl::TileCoord& tile) { return tile.x == x && tile.z == z; });
		}

		const Vector<u8>& FullLayerWeights() {
			std::lock_guard<std::mutex> lock(_mutex);
			if (_full.empty()) {
				Vector<u8> texels(static_cast<size_t>(TerrainImpl::PAGE_TEXELS) * TerrainImpl::PAGE_TEXELS * 4, u8{0}, GetMemoryResource(MemTag::Scene));
				for (size_t at = 0; at < texels.size(); at += 4) {
					texels[at] = 255;
				}
				TerrainTools::BuildTextureChain(texels, 4, false, _full);
			}
			return _full;
		}

		void SetLayers(const LayerWeights& layers, u32 count) {
			_layers = layers;
			_layerCount = count;
		}

		void ScaleErrors(u32 first, u32 last, f32 factor) {
			_scaledFirst = first;
			_scaledLast = last;
			_errorFactor = factor;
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
		Shape _shape = Shape::Model;
		NodeForm _form = NodeForm::Bounds;
		std::vector<TerrainImpl::TileCoord> _tiles;
		mutable std::mutex _mutex;
		std::vector<TerrainImpl::PageKey> _log;
		std::vector<TerrainImpl::TileCoord> _failing;
		std::atomic<u64> _revision{0};
		std::atomic<bool> _stalled{false};
		std::atomic<bool> _textures{true};
		u32 _scaledFirst = 0;
		u32 _scaledLast = 0;
		f32 _errorFactor = 1.0f;
		bool _normals = true;
		f64 _tilt = 0.0;
		i32 _wideLevel = -1;
		LayerWeights _layers;
		u32 _layerCount = 1;
		Vector<u8> _full{GetMemoryResource(MemTag::Scene)};
		std::function<u8(u16, i64, i64)> _detailDensity;
		u32 _detailKinds = 0;
		std::vector<FixtureTree> _trees;
	};

} // namespace TerrainTest
