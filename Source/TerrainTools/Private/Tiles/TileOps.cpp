#include "Tiles/TileOps.h"

#include "Sources/TileReader.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr f64 MOST = 65535.0;

		struct Side {
			i32 dx = 0;
			i32 dz = 0;
		};

		constexpr Side Sides[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
		constexpr Side Corners[] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};

		SampleRect SharedLine(i32 x, i32 z, i32 cells, Side side) {
			const i32 firstX = x * cells;
			const i32 firstZ = z * cells;
			if (side.dx != 0) {
				const i32 column = side.dx < 0 ? firstX : firstX + cells;
				return SampleRect{column, firstZ, column, firstZ + cells};
			}
			const i32 row = side.dz < 0 ? firstZ : firstZ + cells;
			return SampleRect{firstX, row, firstX + cells, row};
		}

		f32 Catmull(f32 p0, f32 p1, f32 p2, f32 p3, f32 t) {
			return p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
		}

		template <typename T>
		f32 Bicubic(const Grid<T>& grid, f64 u, f64 v) {
			const i32 x1 = static_cast<i32>(std::floor(u));
			const i32 z1 = static_cast<i32>(std::floor(v));
			const f32 tx = static_cast<f32>(u - x1);
			const f32 tz = static_cast<f32>(v - z1);
			const auto at = [&grid](i32 x, i32 z) {
				x = std::clamp(x, grid.x, grid.x + static_cast<i32>(grid.width) - 1);
				z = std::clamp(z, grid.z, grid.z + static_cast<i32>(grid.height) - 1);
				return static_cast<f32>(*grid.At(x, z));
			};
			f32 rows[4];
			for (i32 row = 0; row < 4; ++row) {
				const i32 z = z1 - 1 + row;
				rows[row] = Catmull(at(x1 - 1, z), at(x1, z), at(x1 + 1, z), at(x1 + 2, z), tx);
			}
			return Catmull(rows[0], rows[1], rows[2], rows[3], tz);
		}

		void Normalize(Vector<TileLayerWeights>& planes, size_t samples) {
			for (size_t at = 0; at < samples; ++at) {
				u32 sum = 0;
				size_t largest = 0;
				for (size_t plane = 0; plane < planes.size(); ++plane) {
					sum += planes[plane].weights[at];
					largest = planes[plane].weights[at] > planes[largest].weights[at] ? plane : largest;
				}
				if (sum == 255 || planes.empty()) {
					continue;
				}
				if (sum == 0) {
					planes[0].weights[at] = 255;
					continue;
				}
				u32 given = 0;
				for (TileLayerWeights& plane : planes) {
					plane.weights[at] = static_cast<u8>(plane.weights[at] * 255u / sum);
					given += plane.weights[at];
				}
				planes[largest].weights[at] = static_cast<u8>(planes[largest].weights[at] + (255u - given));
			}
		}

	} // anonymous namespace

	str TileFileNameOf(i32 x, i32 z) {
		return std::format("x{}_z{}.slterraintile", x, z);
	}

	bool HasNeighborTile(const TileReader& reader, i32 x, i32 z) {
		for (const Side& side : Sides) {
			if (reader.Find(x + side.dx, z + side.dz)) {
				return true;
			}
		}
		return false;
	}

	bool MakeNeighborTile(TileReader& reader, i32 x, i32 z, u16 flat, bool fill, TileData& out, str& outError) {
		const TerrainGrid& grid = reader.GetGrid();
		MakeFlatTile(out, grid.tilePages, x, z, flat);
		const u32 side = out.GetSide();
		const i32 cells = static_cast<i32>(side) - 1;
		const size_t count = static_cast<size_t>(side) * side;
		Vector<u8> known(count, u8{0}, GetMemoryResource(MemTag::Editor));
		Vector<u16> layers{GetMemoryResource(MemTag::Editor)};
		bool holes = false;
		const auto mark = [&](const SampleRect& line) {
			Grid<u16> heights;
			if (!reader.ReadHeights(line, heights, outError)) {
				return false;
			}
			for (i32 sz = line.firstZ; sz <= line.lastZ; ++sz) {
				for (i32 sx = line.firstX; sx <= line.lastX; ++sx) {
					const size_t at = static_cast<size_t>(sz - z * cells) * side + static_cast<size_t>(sx - x * cells);
					out.heights[at] = *heights.At(sx, sz);
					known[at] = 1;
				}
			}
			Vector<u16> planes{GetMemoryResource(MemTag::Editor)};
			if (!reader.ListPlanes(line, planes, outError)) {
				return false;
			}
			for (const u16 plane : planes) {
				if (plane == HOLE_PLANE) {
					holes = true;
				} else if (std::find(layers.begin(), layers.end(), plane) == layers.end()) {
					layers.push_back(plane);
				}
			}
			return true;
		};
		Vector<SampleRect> lines{GetMemoryResource(MemTag::Editor)};
		for (const Side& near : Sides) {
			if (reader.Find(x + near.dx, z + near.dz)) {
				lines.push_back(SharedLine(x, z, cells, near));
			}
		}
		for (const Side& corner : Corners) {
			if (reader.Find(x + corner.dx, z + corner.dz)) {
				const i32 cornerX = x * cells + (corner.dx < 0 ? 0 : cells);
				const i32 cornerZ = z * cells + (corner.dz < 0 ? 0 : cells);
				lines.push_back(SampleRect{cornerX, cornerZ, cornerX, cornerZ});
			}
		}
		for (const SampleRect& line : lines) {
			if (!mark(line)) {
				return false;
			}
		}
		std::sort(layers.begin(), layers.end());
		if (!layers.empty() && !(layers.size() == 1 && layers[0] == 0)) {
			if (layers[0] != 0) {
				layers.insert(layers.begin(), u16{0});
			}
			for (const u16 layer : layers) {
				TileLayerWeights& plane = out.weights.emplace_back();
				plane.layer = layer;
				plane.weights.assign(count, layer == 0 ? u8{255} : u8{0});
			}
		}
		if (holes) {
			out.holes.assign(count, u8{0});
		}
		for (const SampleRect& line : lines) {
			for (TileLayerWeights& plane : out.weights) {
				Grid<u8> values;
				if (!reader.ReadPlane(line, plane.layer, values, outError)) {
					return false;
				}
				for (i32 sz = line.firstZ; sz <= line.lastZ; ++sz) {
					for (i32 sx = line.firstX; sx <= line.lastX; ++sx) {
						plane.weights[static_cast<size_t>(sz - z * cells) * side + static_cast<size_t>(sx - x * cells)] = *values.At(sx, sz);
					}
				}
			}
			if (holes) {
				Grid<u8> values;
				if (!reader.ReadPlane(line, HOLE_PLANE, values, outError)) {
					return false;
				}
				for (i32 sz = line.firstZ; sz <= line.lastZ; ++sz) {
					for (i32 sx = line.firstX; sx <= line.lastX; ++sx) {
						out.holes[static_cast<size_t>(sz - z * cells) * side + static_cast<size_t>(sx - x * cells)] = *values.At(sx, sz);
					}
				}
			}
		}
		if (fill && !lines.empty()) {
			const auto edge = [&](u32 column, u32 row, f32 values[4], f32 weights[4], const auto& read) {
				u32 used = 0;
				const u32 last = static_cast<u32>(cells);
				const u32 places[4][2] = {{0, row}, {last, row}, {column, 0}, {column, last}};
				const u32 distances[4] = {column, last - column, row, last - row};
				for (u32 at = 0; at < 4; ++at) {
					const size_t place = static_cast<size_t>(places[at][1]) * side + places[at][0];
					if (known[place] && distances[at] > 0) {
						values[used] = read(place);
						weights[used] = 1.0f / static_cast<f32>(distances[at] * distances[at]);
						++used;
					}
				}
				return used;
			};
			for (u32 row = 1; row < side - 1; ++row) {
				for (u32 column = 1; column < side - 1; ++column) {
					const size_t at = static_cast<size_t>(row) * side + column;
					f32 values[4];
					f32 weights[4];
					const u32 used = edge(column, row, values, weights, [&](size_t place) { return static_cast<f32>(out.heights[place]); });
					f32 sum = 0.0f;
					f32 total = 0.0f;
					for (u32 index = 0; index < used; ++index) {
						sum += values[index] * weights[index];
						total += weights[index];
					}
					if (total > 0.0f) {
						out.heights[at] = static_cast<u16>(std::lround(std::clamp(sum / total, 0.0f, static_cast<f32>(MOST))));
					}
					for (TileLayerWeights& plane : out.weights) {
						const u32 near = edge(column, row, values, weights, [&](size_t place) { return static_cast<f32>(plane.weights[place]); });
						f32 weighted = 0.0f;
						f32 weightTotal = 0.0f;
						for (u32 index = 0; index < near; ++index) {
							weighted += values[index] * weights[index];
							weightTotal += weights[index];
						}
						if (weightTotal > 0.0f) {
							plane.weights[at] = static_cast<u8>(std::lround(std::clamp(weighted / weightTotal, 0.0f, 255.0f)));
						}
					}
				}
			}
			Normalize(out.weights, count);
		}
		NormalizeTileLayers(out.weights);
		if (std::all_of(out.holes.begin(), out.holes.end(), [](u8 value) { return value == 0; })) {
			out.holes.clear();
		}
		return true;
	}

	void GridTilesCovering(const TerrainGrid& old, std::span<const TileCoord> tiles, const TerrainGrid& grid, Vector<TileCoord>& out) {
		out.clear();
		const f64 oldSize = static_cast<f64>(PAGE_CELLS * old.tilePages) * old.spacing;
		const f64 size = static_cast<f64>(PAGE_CELLS * grid.tilePages) * grid.spacing;
		for (const TileCoord& tile : tiles) {
			const i32 firstX = static_cast<i32>(std::floor(tile.x * oldSize / size + 1e-9));
			const i32 firstZ = static_cast<i32>(std::floor(tile.z * oldSize / size + 1e-9));
			const i32 lastX = static_cast<i32>(std::ceil((tile.x + 1) * oldSize / size - 1e-9)) - 1;
			const i32 lastZ = static_cast<i32>(std::ceil((tile.z + 1) * oldSize / size - 1e-9)) - 1;
			for (i32 z = firstZ; z <= lastZ; ++z) {
				for (i32 x = firstX; x <= lastX; ++x) {
					out.push_back(TileCoord{x, z});
				}
			}
		}
		std::sort(out.begin(), out.end(), [](const TileCoord& a, const TileCoord& b) { return a.z != b.z ? a.z < b.z : a.x < b.x; });
		out.erase(std::unique(out.begin(), out.end(), [](const TileCoord& a, const TileCoord& b) { return a.x == b.x && a.z == b.z; }), out.end());
	}

	bool ResampleGridTile(TileReader& old, const TerrainGrid& grid, i32 x, i32 z, TileData& out, str& outError) {
		const TerrainGrid& from = old.GetGrid();
		MakeFlatTile(out, grid.tilePages, x, z, 0);
		const u32 side = out.GetSide();
		const i32 cells = static_cast<i32>(side) - 1;
		const f64 scale = static_cast<f64>(grid.spacing) / from.spacing;
		const f64 firstU = static_cast<f64>(x) * cells * scale;
		const f64 firstV = static_cast<f64>(z) * cells * scale;
		const f64 lastU = static_cast<f64>(x * cells + cells) * scale;
		const f64 lastV = static_cast<f64>(z * cells + cells) * scale;
		const SampleRect rect{static_cast<i32>(std::floor(firstU)) - 1, static_cast<i32>(std::floor(firstV)) - 1, static_cast<i32>(std::ceil(lastU)) + 2,
							  static_cast<i32>(std::ceil(lastV)) + 2};
		Grid<u16> heights;
		if (!old.ReadHeights(rect, heights, outError)) {
			return false;
		}
		Vector<u16> planes{GetMemoryResource(MemTag::Editor)};
		if (!old.ListPlanes(rect, planes, outError)) {
			return false;
		}
		const bool holes = !planes.empty() && planes.back() == HOLE_PLANE;
		if (holes) {
			planes.pop_back();
		}
		Vector<Grid<u8>> weights{GetMemoryResource(MemTag::Editor)};
		weights.resize(planes.size());
		for (size_t at = 0; at < planes.size(); ++at) {
			if (!old.ReadPlane(rect, planes[at], weights[at], outError)) {
				return false;
			}
		}
		Grid<u8> holeGrid;
		if (holes && !old.ReadPlane(rect, HOLE_PLANE, holeGrid, outError)) {
			return false;
		}
		const size_t count = static_cast<size_t>(side) * side;
		if (!(planes.size() == 1 && planes[0] == 0)) {
			for (const u16 layer : planes) {
				TileLayerWeights& plane = out.weights.emplace_back();
				plane.layer = layer;
				plane.weights.assign(count, u8{0});
			}
		}
		if (holes) {
			out.holes.assign(count, u8{0});
		}
		for (u32 row = 0; row < side; ++row) {
			const f64 v = (static_cast<f64>(z) * cells + row) * scale;
			for (u32 column = 0; column < side; ++column) {
				const f64 u = (static_cast<f64>(x) * cells + column) * scale;
				const size_t at = static_cast<size_t>(row) * side + column;
				const f64 meters = from.heightBase + static_cast<f64>(Bicubic(heights, u, v)) * from.heightStep;
				out.heights[at] = static_cast<u16>(std::clamp(std::round((meters - grid.heightBase) / grid.heightStep), 0.0, MOST));
				for (size_t plane = 0; plane < out.weights.size(); ++plane) {
					out.weights[plane].weights[at] = static_cast<u8>(std::lround(std::clamp(Bicubic(weights[plane], u, v), 0.0f, 255.0f)));
				}
				if (holes) {
					out.holes[at] = *holeGrid.At(static_cast<i32>(std::lround(u)), static_cast<i32>(std::lround(v)));
				}
			}
		}
		Normalize(out.weights, count);
		NormalizeTileLayers(out.weights);
		if (std::all_of(out.holes.begin(), out.holes.end(), [](u8 value) { return value == 0; })) {
			out.holes.clear();
		}
		return true;
	}

	bool MixWeights(std::span<const u8> imported, std::span<const u32> importedPlanes, std::span<const u8> before, std::span<u8> after) {
		u32 sum = 0;
		for (const u8 value : imported) {
			sum += value;
		}
		u32 others = 0;
		for (u32 place = 0; place < before.size(); ++place) {
			others += std::find(importedPlanes.begin(), importedPlanes.end(), place) != importedPlanes.end() ? 0u : before[place];
		}
		if (sum + others == 0) {
			return false;
		}
		const u32 scale = std::max(sum, 255u);
		const u32 rest = sum >= 255 ? 0u : 255u - sum;
		u32 given = 0;
		u32 largest = 0;
		for (u32 place = 0; place < before.size(); ++place) {
			const auto channel = std::find(importedPlanes.begin(), importedPlanes.end(), place);
			u32 value = 0;
			if (channel != importedPlanes.end()) {
				value = imported[static_cast<size_t>(channel - importedPlanes.begin())] * 255u / scale;
			} else if (others > 0) {
				value = before[place] * rest / others;
			}
			after[place] = static_cast<u8>(value);
			largest = value > after[largest] ? place : largest;
			given += value;
		}
		after[largest] = static_cast<u8>(after[largest] + (255u - given));
		return true;
	}

	bool AssignTileWeights(TileData& tile, std::span<const u16> layers, const Grid<u8>& values) {
		const u32 side = tile.GetSide();
		const i32 cells = static_cast<i32>(side) - 1;
		const SampleRect rect{std::max(values.x, tile.x * cells), std::max(values.z, tile.z * cells),
							  std::min(values.x + static_cast<i32>(values.width) - 1, tile.x * cells + cells),
							  std::min(values.z + static_cast<i32>(values.height) - 1, tile.z * cells + cells)};
		if (layers.empty() || values.channels != layers.size() || rect.firstX > rect.lastX || rect.firstZ > rect.lastZ) {
			return false;
		}
		const size_t count = static_cast<size_t>(side) * side;
		if (tile.weights.empty()) {
			TileLayerWeights& base = tile.weights.emplace_back();
			base.layer = 0;
			base.weights.assign(count, u8{255});
		}
		for (const u16 layer : layers) {
			auto at = std::find_if(tile.weights.begin(), tile.weights.end(), [layer](const TileLayerWeights& plane) { return plane.layer >= layer; });
			if (at == tile.weights.end() || at->layer != layer) {
				at = tile.weights.insert(at, TileLayerWeights{});
				at->layer = layer;
				at->weights.assign(count, u8{0});
			}
		}
		const size_t planes = tile.weights.size();
		Vector<u32> importedPlanes(layers.size(), 0u, GetMemoryResource(MemTag::Editor));
		for (size_t channel = 0; channel < layers.size(); ++channel) {
			for (size_t place = 0; place < planes; ++place) {
				importedPlanes[channel] = tile.weights[place].layer == layers[channel] ? static_cast<u32>(place) : importedPlanes[channel];
			}
		}
		Vector<u8> before(planes, u8{0}, GetMemoryResource(MemTag::Editor));
		Vector<u8> after(planes, u8{0}, GetMemoryResource(MemTag::Editor));
		for (i32 z = rect.firstZ; z <= rect.lastZ; ++z) {
			for (i32 x = rect.firstX; x <= rect.lastX; ++x) {
				const size_t at = static_cast<size_t>(z - tile.z * cells) * side + static_cast<size_t>(x - tile.x * cells);
				for (size_t place = 0; place < planes; ++place) {
					before[place] = tile.weights[place].weights[at];
				}
				if (!MixWeights(std::span<const u8>(values.At(x, z), layers.size()), importedPlanes, before, after)) {
					continue;
				}
				for (size_t place = 0; place < planes; ++place) {
					tile.weights[place].weights[at] = after[place];
				}
			}
		}
		NormalizeTileLayers(tile.weights);
		return true;
	}

} // namespace Shalltear::TerrainTools
