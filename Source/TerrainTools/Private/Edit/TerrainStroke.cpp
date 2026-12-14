#include "Edit/TerrainStroke.h"

#include "Shalltear/Core/Log.h"

#include "Tiles/TileOps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		// longer cursor move = jump (path not filled)
		constexpr f32 JUMP_RADII = 64.0f;
		constexpr u32 MOST_DABS = 100000;
		constexpr u8 HOLE = 255;
		constexpr f32 HOLE_COVERAGE = 0.5f;
		constexpr f32 MOST_STEPS = 65535.0f;

		u64 PackPlace(i32 x, i32 z) {
			return (static_cast<u64>(static_cast<u32>(z)) << 32) | static_cast<u32>(x);
		}

		// past all weights layers, under PackBlock's 10 plane bits
		constexpr u32 DETAIL_PLANE_KEYS = 960;

		u32 PlaneKey(StrokePlane plane, u16 layer) {
			if (plane == StrokePlane::Details) {
				return DETAIL_PLANE_KEYS + layer;
			}
			return plane == StrokePlane::Weights ? 2u + layer : static_cast<u32>(plane);
		}

		u64 PackBlock(u32 tile, u32 plane, u32 blockX, u32 blockZ) {
			return (static_cast<u64>(tile) << 50) | (static_cast<u64>(plane) << 40) | (static_cast<u64>(blockZ) << 20) | blockX;
		}

		f32 NextRandom(u64& state) {
			state ^= state >> 12;
			state ^= state << 25;
			state ^= state >> 27;
			return static_cast<f32>((state * 0x2545F4914F6CDD1Dull) >> 40) / 16777216.0f;
		}

		void Grow(PageEdit& bounds, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ) {
			if (bounds.firstX > bounds.lastX) {
				bounds.firstX = firstX;
				bounds.firstZ = firstZ;
				bounds.lastX = lastX;
				bounds.lastZ = lastZ;
				return;
			}
			bounds.firstX = std::min(bounds.firstX, firstX);
			bounds.firstZ = std::min(bounds.firstZ, firstZ);
			bounds.lastX = std::max(bounds.lastX, lastX);
			bounds.lastZ = std::max(bounds.lastZ, lastZ);
		}

		size_t SampleBytes(StrokePlane plane) {
			return plane == StrokePlane::Heights ? sizeof(u16) : sizeof(u8);
		}

		u8 EditPlanes(StrokePlane plane) {
			if (plane == StrokePlane::Details) {
				return EDIT_DETAILS;
			}
			if (plane == StrokePlane::Trees) {
				return EDIT_TREES;
			}
			return plane == StrokePlane::Heights ? EDIT_HEIGHTS : EDIT_WEIGHTS;
		}

		u8 ImplicitWeight(const DecodedTile& data, StrokePlane plane, u16 layer) {
			return plane == StrokePlane::Weights && layer == 0 && data.weights.empty() ? u8{255} : u8{0};
		}

		TileLayerWeights* FindWeights(DecodedTile& data, u16 layer) {
			for (TileLayerWeights& weights : data.weights) {
				if (weights.layer == layer) {
					return &weights;
				}
			}
			return nullptr;
		}

		TileDetailDensity* FindDetail(DecodedTile& data, u16 kind) {
			for (TileDetailDensity& detail : data.details) {
				if (detail.kind == kind) {
					return &detail;
				}
			}
			return nullptr;
		}

		const u8* FindPlane(DecodedTile& data, StrokePlane plane, u16 layer) {
			if (plane == StrokePlane::Details) {
				const TileDetailDensity* detail = FindDetail(data, layer);
				return detail ? detail->density.data() : nullptr;
			}
			if (plane == StrokePlane::Heights) {
				return reinterpret_cast<const u8*>(data.heights.data());
			}
			if (plane == StrokePlane::Weights) {
				const TileLayerWeights* weights = FindWeights(data, layer);
				return weights ? weights->weights.data() : nullptr;
			}
			return data.holes.empty() ? nullptr : data.holes.data();
		}

		u8* MakeWeights(DecodedTile& data, u16 layer, size_t samples) {
			if (data.weights.empty() && layer != 0) {
				TileLayerWeights& first = data.weights.emplace_back();
				first.layer = 0;
				first.weights.assign(samples, u8{255});
			}
			if (TileLayerWeights* found = FindWeights(data, layer)) {
				return found->weights.data();
			}
			const u8 fill = ImplicitWeight(data, StrokePlane::Weights, layer);
			auto at = std::find_if(data.weights.begin(), data.weights.end(), [layer](const TileLayerWeights& weights) { return weights.layer > layer; });
			at = data.weights.insert(at, TileLayerWeights{});
			at->layer = layer;
			at->weights.assign(samples, fill);
			return at->weights.data();
		}

		u8* MakePlane(DecodedTile& data, StrokePlane plane, u16 layer, size_t samples) {
			if (plane == StrokePlane::Details) {
				if (TileDetailDensity* found = FindDetail(data, layer)) {
					return found->density.data();
				}
				auto at = std::find_if(data.details.begin(), data.details.end(), [layer](const TileDetailDensity& detail) { return detail.kind > layer; });
				at = data.details.insert(at, TileDetailDensity{});
				at->kind = layer;
				at->density.assign(samples, u8{0});
				return at->density.data();
			}
			if (plane == StrokePlane::Heights) {
				return reinterpret_cast<u8*>(data.heights.data());
			}
			if (plane == StrokePlane::Weights) {
				return MakeWeights(data, layer, samples);
			}
			if (data.holes.empty()) {
				data.holes.assign(samples, u8{0});
			}
			return data.holes.data();
		}

		void DropEmptyHoles(DecodedTile& data) {
			if (!data.holes.empty() && std::all_of(data.holes.begin(), data.holes.end(), [](u8 value) { return value == 0; })) {
				data.holes.clear();
			}
		}

		void DropEmptyDetails(DecodedTile& data) {
			std::erase_if(data.details, [](const TileDetailDensity& detail) {
				return std::all_of(detail.density.begin(), detail.density.end(), [](u8 value) { return value == 0; });
			});
		}

		void DropEmptyPlanes(DecodedTile& data) {
			DropEmptyHoles(data);
			DropEmptyDetails(data);
			NormalizeTileLayers(data.weights);
		}

		bool IsHoleOperation(StrokeOperation operation) {
			return operation == StrokeOperation::PaintHoles || operation == StrokeOperation::FillHoles;
		}

	} // anonymous namespace

	u64 StrokeUndo::GetBytes() const {
		u64 bytes = sizeof(StrokeUndo) + tiles.size() * sizeof(StrokeTileRef);
		for (const StrokeBlock& block : blocks) {
			bytes += sizeof(StrokeBlock) + block.bytes.size();
		}
		for (const StrokeTrees& saved : trees) {
			bytes += sizeof(StrokeTrees) + saved.trees.size() * sizeof(TileTree);
		}
		return bytes;
	}

	bool SwapStrokeBlocks(HotTileSet& hot, StrokeUndo& undo, str& outError) {
		for (const StrokeTileRef& ref : undo.tiles) {
			if (!hot.Find(ref.x, ref.z) && !hot.Heat(ref.x, ref.z, ref.path, ref.asset, nullptr, outError)) {
				return false;
			}
		}
		const size_t side = hot.GetSide();
		u8 planes = 0;
		{
			std::unique_lock lock(hot.GetMutex());
			for (StrokeBlock& block : undo.blocks) {
				const StrokeTileRef& ref = undo.tiles[block.tile];
				HotTile* tile = hot.Find(ref.x, ref.z);
				const size_t bytes = SampleBytes(block.plane);
				u8* plane = MakePlane(*tile->data, block.plane, block.layer, side * side);
				const u32 x0 = static_cast<u32>(block.blockX) * STROKE_BLOCK;
				const u32 z0 = static_cast<u32>(block.blockZ) * STROKE_BLOCK;
				for (u32 z = 0; z < block.height; ++z) {
					u8* row = plane + ((z0 + z) * side + x0) * bytes;
					std::swap_ranges(row, row + block.width * bytes, block.bytes.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z) * block.width * bytes));
				}
				if (block.plane == StrokePlane::Heights) {
					hot.MarkHeights(*tile, static_cast<i32>(x0), static_cast<i32>(z0), static_cast<i32>(x0 + block.width) - 1,
									static_cast<i32>(z0 + block.height) - 1);
				} else {
					hot.MarkDirty(*tile);
				}
				planes |= EditPlanes(block.plane);
			}
			for (StrokeTrees& saved : undo.trees) {
				const StrokeTileRef& ref = undo.tiles[saved.tile];
				HotTile* tile = hot.Find(ref.x, ref.z);
				tile->data->trees.swap(saved.trees);
				hot.MarkDirty(*tile);
				planes |= EDIT_TREES;
			}
			for (const StrokeTileRef& ref : undo.tiles) {
				if (HotTile* tile = hot.Find(ref.x, ref.z)) {
					DropEmptyPlanes(*tile->data);
				}
			}
			hot.RefinePatches();
		}
		PageEdit edit = undo.bounds;
		edit.planes = planes;
		edit.final = true;
		hot.NoteEdit(edit);
		return true;
	}

	TerrainStroke::TerrainStroke(std::shared_ptr<HotTileSet> hot, TileReader& reader, StrokeOperation operation, const StrokeBrush& brush,
								 const StrokeParams& params, u64 seed)
		: _hot(std::move(hot)), _reader(reader), _operation(operation), _brush(brush), _params(params), _random(seed != 0 ? seed : 1) {}

	TerrainStroke::~TerrainStroke() {
		Release();
	}

	void TerrainStroke::Release() {
		for (const TileCoord& coord : _held) {
			if (HotTile* tile = _hot->Find(coord.x, coord.z); tile && tile->strokes > 0) {
				--tile->strokes;
			}
		}
		_held.clear();
	}

	void TerrainStroke::Clear() {
		Release();
		_blocks.clear();
		_blockIndex.clear();
		_coverage.clear();
		_coverageIndex.clear();
		_savedIndex.clear();
		_paint.clear();
		_paintIndex.clear();
		_checkedPages.clear();
	}

	Vector<PageKey> TerrainStroke::TakeCrowdedPages() {
		Vector<PageKey> taken = std::move(_crowded);
		_crowded.clear();
		return taken;
	}

	u32 TerrainStroke::TileRef(i32 tileX, i32 tileZ) {
		for (u32 at = 0; at < _undo.tiles.size(); ++at) {
			if (_undo.tiles[at].x == tileX && _undo.tiles[at].z == tileZ) {
				return at;
			}
		}
		StrokeTileRef ref;
		ref.x = tileX;
		ref.z = tileZ;
		if (const TileFile* file = _reader.Find(tileX, tileZ)) {
			ref.path = file->path;
			ref.asset = file->asset;
		}
		_undo.tiles.push_back(std::move(ref));
		return static_cast<u32>(_undo.tiles.size() - 1);
	}

	bool TerrainStroke::HeatOver(const Rect& rect) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
			for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
				const TileFile* file = _reader.Find(tileX, tileZ);
				if (!file) {
					continue;
				}
				HotTile* tile = _hot->Find(tileX, tileZ);
				if (!tile) {
					const u32 limit = _hot->GetLimit();
					if (limit > 0 && CountDirtyHotTiles() >= limit) {
						_limited = true;
						return false;
					}
					const std::shared_ptr<const DecodedTile> cached = _reader.FindCached(tileX, tileZ);
					str error;
					if (!_hot->Heat(tileX, tileZ, file->path, file->asset, cached.get(), error)) {
						if (_error.empty()) {
							_error = error;
							SLT_LOG_WARN("Terrain", "{}", error);
						}
						return false;
					}
					tile = _hot->Find(tileX, tileZ);
				}
				if (std::none_of(_held.begin(), _held.end(), [&](const TileCoord& held) { return held.x == tileX && held.z == tileZ; })) {
					_held.push_back(TileCoord{tileX, tileZ});
					++tile->strokes;
				}
			}
		}
		return true;
	}

	f32 TerrainStroke::LoadSample(i32 x, i32 z) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 tileX = FloorDivide(x, cells);
		const i32 tileZ = FloorDivide(z, cells);
		const i32 localX = x - tileX * cells;
		const i32 localZ = z - tileZ * cells;
		const i32 tries[4][2] = {{0, 0}, {localX == 0 ? -1 : 0, 0}, {0, localZ == 0 ? -1 : 0}, {localX == 0 ? -1 : 0, localZ == 0 ? -1 : 0}};
		for (const auto& [dx, dz] : tries) {
			if (const DecodedTile* data = _hot->FindDataLocked(tileX + dx, tileZ + dz)) {
				return static_cast<f32>(data->heights[static_cast<size_t>(localZ - dz * cells) * side + static_cast<size_t>(localX - dx * cells)]);
			}
		}
		return std::numeric_limits<f32>::quiet_NaN();
	}

	TerrainStroke::WorkBlock& TerrainStroke::WorkBlockAt(i32 blockX, i32 blockZ) {
		const auto [at, made] = _blockIndex.try_emplace(PackPlace(blockX, blockZ), static_cast<u32>(_blocks.size()));
		if (!made) {
			return *_blocks[at->second];
		}
		WorkBlock& block = *_blocks.emplace_back(std::make_unique<WorkBlock>());
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 x0 = blockX * static_cast<i32>(STROKE_BLOCK);
		const i32 z0 = blockZ * static_cast<i32>(STROKE_BLOCK);
		const i32 tileX = FloorDivide(x0, cells);
		const i32 tileZ = FloorDivide(z0, cells);
		const DecodedTile* data = _hot->FindDataLocked(tileX, tileZ);
		for (u32 z = 0; z < STROKE_BLOCK; ++z) {
			f32* row = block.values + static_cast<size_t>(z) * STROKE_BLOCK;
			if (!data) {
				for (u32 x = 0; x < STROKE_BLOCK; ++x) {
					row[x] = LoadSample(x0 + static_cast<i32>(x), z0 + static_cast<i32>(z));
				}
				continue;
			}
			const u16* heights = data->heights.data() + static_cast<size_t>(z0 + static_cast<i32>(z) - tileZ * cells) * side + static_cast<size_t>(x0 - tileX * cells);
			for (u32 x = 0; x < STROKE_BLOCK; ++x) {
				row[x] = static_cast<f32>(heights[x]);
			}
		}
		return block;
	}

	TerrainStroke::WorkBlock& TerrainStroke::CoverageAt(i32 blockX, i32 blockZ) {
		const auto [at, made] = _coverageIndex.try_emplace(PackPlace(blockX, blockZ), static_cast<u32>(_coverage.size()));
		if (made) {
			_coverage.push_back(std::make_unique<WorkBlock>());
			std::fill(std::begin(_coverage.back()->values), std::end(_coverage.back()->values), 0.0f);
		}
		return *_coverage[at->second];
	}

	u32 TerrainStroke::SaveBlock(HotTile& tile, u32 ref, StrokePlane plane, u16 layer, i32 localX, i32 localZ) {
		const u32 blockX = static_cast<u32>(localX) / STROKE_BLOCK;
		const u32 blockZ = static_cast<u32>(localZ) / STROKE_BLOCK;
		const auto [saved, made] = _savedIndex.try_emplace(PackBlock(ref, PlaneKey(plane, layer), blockX, blockZ), static_cast<u32>(_undo.blocks.size()));
		const u32 index = saved->second;
		if (!made) {
			return index;
		}
		const u32 side = _hot->GetSide();
		const size_t bytes = SampleBytes(plane);
		StrokeBlock& block = _undo.blocks.emplace_back();
		block.tile = ref;
		block.plane = plane;
		block.layer = layer;
		block.blockX = static_cast<u16>(blockX);
		block.blockZ = static_cast<u16>(blockZ);
		block.width = static_cast<u16>(std::min(STROKE_BLOCK, side - blockX * STROKE_BLOCK));
		block.height = static_cast<u16>(std::min(STROKE_BLOCK, side - blockZ * STROKE_BLOCK));
		block.bytes.assign(static_cast<size_t>(block.width) * block.height * bytes, ImplicitWeight(*tile.data, plane, layer));
		const u8* values = FindPlane(*tile.data, plane, layer);
		if (!values) {
			return index;
		}
		for (u32 z = 0; z < block.height; ++z) {
			std::memcpy(block.bytes.data() + static_cast<size_t>(z) * block.width * bytes,
						values + (static_cast<size_t>(blockZ * STROKE_BLOCK + z) * side + blockX * STROKE_BLOCK) * bytes, block.width * bytes);
		}
		return index;
	}

	void TerrainStroke::NoteChange(StrokePlane plane, const Rect& rect, bool final) {
		PageEdit edit;
		edit.firstX = rect.firstX;
		edit.firstZ = rect.firstZ;
		edit.lastX = rect.lastX;
		edit.lastZ = rect.lastZ;
		edit.planes = EditPlanes(plane);
		edit.final = final;
		_hot->NoteEdit(edit);
	}

	bool TerrainStroke::SmoothNeighborhood(const Rect& rect, i32 reach) {
		str error;
		const SampleRect around{rect.firstX - reach, rect.firstZ - reach, rect.lastX + reach, rect.lastZ + reach};
		if (!_reader.ReadHeights(around, _around, error)) {
			return false;
		}
		const u32 width = _around.width;
		const u32 height = _around.height;
		const size_t stride = static_cast<size_t>(width) + 1;
		_sums.assign(stride * (static_cast<size_t>(height) + 1), 0.0);
		for (u32 z = 0; z < height; ++z) {
			f64 row = 0.0;
			for (u32 x = 0; x < width; ++x) {
				row += static_cast<f64>(_around.values[static_cast<size_t>(z) * width + x]);
				_sums[(static_cast<size_t>(z) + 1) * stride + x + 1] = _sums[static_cast<size_t>(z) * stride + x + 1] + row;
			}
		}
		const u32 rectWidth = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const u32 rectHeight = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
		const f64 count = static_cast<f64>((2 * reach + 1) * (2 * reach + 1));
		_mean.resize(static_cast<size_t>(rectWidth) * rectHeight);
		for (u32 z = 0; z < rectHeight; ++z) {
			for (u32 x = 0; x < rectWidth; ++x) {
				const size_t low = static_cast<size_t>(z) * stride + x;
				const size_t high = (static_cast<size_t>(z) + 2 * reach + 1) * stride + x + 2 * reach + 1;
				const f64 sum = _sums[high] - _sums[(static_cast<size_t>(z) + 2 * reach + 1) * stride + x] - _sums[low + 2 * reach + 1] + _sums[low];
				_mean[static_cast<size_t>(z) * rectWidth + x] = static_cast<f32>(sum / count);
			}
		}
		return true;
	}

	bool TerrainStroke::WriteHeights(const Rect& rect, const Footprint* print) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
			for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
				HotTile* tile = _hot->Find(tileX, tileZ);
				if (!tile) {
					continue;
				}
				const i32 fromX = std::max(rect.firstX, tileX * cells);
				const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
				const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
				const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
				if (fromX > toX || fromZ > toZ) {
					continue;
				}
				u16* heights = tile->data->heights.data();
				u32 ref = ~0u;
				i32 lowX = toX;
				i32 lowZ = toZ;
				i32 highX = fromX;
				i32 highZ = fromZ;
				for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
					for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
						WorkBlock& work = WorkBlockAt(blockX, blockZ);
						const i32 rowFromX = std::max(fromX, blockX * block);
						const i32 rowToX = std::min(toX, blockX * block + block - 1);
						bool saved = false;
						for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
							const f32* weights = print ? print->values.data() + static_cast<size_t>(z - rect.firstZ) * print->width : nullptr;
							const f32* row = work.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
							u16* samples = heights + static_cast<size_t>(z - tileZ * cells) * side;
							for (i32 x = rowFromX; x <= rowToX; ++x) {
								const f32 value = row[x - blockX * block];
								if ((weights && weights[x - rect.firstX] <= 0.0f) || std::isnan(value)) {
									continue;
								}
								const u16 rounded = static_cast<u16>(std::lround(value));
								u16& sample = samples[x - tileX * cells];
								if (sample == rounded) {
									continue;
								}
								if (!saved) {
									if (ref == ~0u) {
										ref = TileRef(tileX, tileZ);
									}
									SaveBlock(*tile, ref, StrokePlane::Heights, 0, x - tileX * cells, z - tileZ * cells);
									saved = true;
								}
								sample = rounded;
								lowX = std::min(lowX, x);
								lowZ = std::min(lowZ, z);
								highX = std::max(highX, x);
								highZ = std::max(highZ, z);
							}
						}
					}
				}
				if (lowX <= highX && lowZ <= highZ) {
					_hot->MarkHeights(*tile, lowX - tileX * cells, lowZ - tileZ * cells, highX - tileX * cells, highZ - tileZ * cells);
					Grow(_undo.bounds, lowX, lowZ, highX, highZ);
					changed = true;
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_HEIGHTS;
		}
		return changed;
	}

	f32 TerrainStroke::Strength(f64 elapsed) const {
		const f32 opacity = _brush.opacity;
		switch (_operation) {
		case StrokeOperation::Raise:
		case StrokeOperation::Lower:
			return (_operation == StrokeOperation::Lower ? -1.0f : 1.0f) * static_cast<f32>(RAISE_RATE * _brush.radius * elapsed) * opacity /
				   _hot->GetGrid().heightStep;
		case StrokeOperation::SetHeight:
			return HalfLifeFraction(elapsed, SET_HEIGHT_HALF_SECONDS) * opacity;
		case StrokeOperation::Smooth:
			return HalfLifeFraction(elapsed, SMOOTH_MIX_HALF_SECONDS) * opacity;
		case StrokeOperation::Stamp:
			return _params.stampHeight * opacity;
		case StrokeOperation::PaintHoles:
		case StrokeOperation::FillHoles:
			return opacity > HOLE_COVERAGE ? opacity : 0.0f;
		case StrokeOperation::PaintLayer:
		case StrokeOperation::PaintDetail:
		case StrokeOperation::EraseDetail:
		case StrokeOperation::EraseDetails:
		case StrokeOperation::PlaceTrees:
		case StrokeOperation::RemoveTrees:
		case StrokeOperation::RemoveTreeKind:
			return opacity;
		}
		return 0.0f;
	}

	void TerrainStroke::ApplyHeights(const Footprint& print, const Rect& rect, f32 strength) {
		if (_operation == StrokeOperation::Smooth && !SmoothNeighborhood(rect, SmoothReach(_brush.radius / _hot->GetGrid().spacing))) {
			return;
		}
		const f32 lowering = _params.blurDirection > 0.0f ? 1.0f - std::min(_params.blurDirection, 1.0f) : 1.0f;
		const f32 raising = _params.blurDirection < 0.0f ? 1.0f + std::max(_params.blurDirection, -1.0f) : 1.0f;
		const f32 mix = std::clamp(_params.maxToAdd, 0.0f, 1.0f);
		const u32 rectWidth = static_cast<u32>(rect.lastX - rect.firstX + 1);
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 blockZ = FloorDivide(rect.firstZ, block); blockZ <= FloorDivide(rect.lastZ, block); ++blockZ) {
				for (i32 blockX = FloorDivide(rect.firstX, block); blockX <= FloorDivide(rect.lastX, block); ++blockX) {
					WorkBlock& work = WorkBlockAt(blockX, blockZ);
					const i32 fromX = std::max(rect.firstX, blockX * block);
					const i32 toX = std::min(rect.lastX, blockX * block + block - 1);
					for (i32 z = std::max(rect.firstZ, blockZ * block); z <= std::min(rect.lastZ, blockZ * block + block - 1); ++z) {
						const f32* weights = print.values.data() + static_cast<size_t>(z - rect.firstZ) * print.width;
						f32* row = work.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
						for (i32 x = fromX; x <= toX; ++x) {
							const f32 weight = weights[x - rect.firstX];
							f32& value = row[x - blockX * block];
							if (weight > 0.0f && std::isnan(value)) {
								value = LoadSample(x, z);
							}
							if (weight <= 0.0f || std::isnan(value)) {
								continue;
							}
							f32 next = value;
							switch (_operation) {
							case StrokeOperation::Raise:
							case StrokeOperation::Lower:
								next += strength * weight;
								break;
							case StrokeOperation::SetHeight:
								next += (_params.target - next) * strength * weight;
								break;
							case StrokeOperation::Smooth: {
								const f32 delta = _mean[static_cast<size_t>(z - rect.firstZ) * rectWidth + static_cast<size_t>(x - rect.firstX)] - next;
								next += delta * strength * weight * (delta < 0.0f ? lowering : raising);
								break;
							}
							case StrokeOperation::Stamp: {
								const f32 shape = strength * weight;
								const f32 added = _params.subtract ? next - shape : next + shape;
								const f32 kept = _params.subtract ? std::min(next, _params.stampBase - shape) : std::max(next, _params.stampBase + shape);
								next = kept + (added - kept) * mix;
								break;
							}
							default:
								break;
							}
							value = std::clamp(next, 0.0f, MOST_STEPS);
						}
					}
				}
			}
			changed = WriteHeights(rect, &print);
		}
		if (changed) {
			NoteChange(StrokePlane::Heights, rect, false);
		}
	}

	void TerrainStroke::ApplyHoles(const Footprint& print, const Rect& rect) {
		const u8 wanted = _operation == StrokeOperation::PaintHoles ? HOLE : u8{0};
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					if (!tile) {
						continue;
					}
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (fromX > toX || fromZ > toZ) {
						continue;
					}
					u32 ref = ~0u;
					i32 lowX = toX;
					i32 lowZ = toZ;
					i32 highX = fromX;
					i32 highZ = fromZ;
					for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
						for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
							WorkBlock& cover = CoverageAt(blockX, blockZ);
							const i32 rowFromX = std::max(fromX, blockX * block);
							const i32 rowToX = std::min(toX, blockX * block + block - 1);
							bool saved = false;
							for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
								const f32* weights = print.values.data() + static_cast<size_t>(z - rect.firstZ) * print.width;
								f32* covered = cover.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
								for (i32 x = rowFromX; x <= rowToX; ++x) {
									const f32 weight = weights[x - rect.firstX];
									if (weight <= 0.0f) {
										continue;
									}
									f32& coverage = covered[x - blockX * block];
									coverage = std::max(coverage, weight * _brush.opacity);
									if (coverage <= HOLE_COVERAGE) {
										continue;
									}
									const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
									const u8* holes = FindPlane(*tile->data, StrokePlane::Holes, 0);
									if ((holes ? holes[at] : u8{0}) == wanted) {
										continue;
									}
									if (!saved) {
										if (ref == ~0u) {
											ref = TileRef(tileX, tileZ);
										}
										SaveBlock(*tile, ref, StrokePlane::Holes, 0, x - tileX * cells, z - tileZ * cells);
										saved = true;
									}
									MakePlane(*tile->data, StrokePlane::Holes, 0, side * side)[at] = wanted;
									lowX = std::min(lowX, x);
									lowZ = std::min(lowZ, z);
									highX = std::max(highX, x);
									highZ = std::max(highZ, z);
								}
							}
						}
					}
					if (lowX <= highX && lowZ <= highZ) {
						DropEmptyHoles(*tile->data);
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, lowX, lowZ, highX, highZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_WEIGHTS;
			NoteChange(StrokePlane::Holes, rect, false);
		}
	}

	void TerrainStroke::ApplyDetails(const Footprint& print, const Rect& rect) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		const bool paint = _operation == StrokeOperation::PaintDetail;
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (!tile || fromX > toX || fromZ > toZ) {
						continue;
					}
					_detailKinds.clear();
					if (_operation == StrokeOperation::EraseDetails) {
						for (const TileDetailDensity& detail : tile->data->details) {
							_detailKinds.push_back(detail.kind);
						}
					} else {
						_detailKinds.push_back(_params.detail);
					}
					u32 ref = ~0u;
					i32 lowX = toX;
					i32 lowZ = toZ;
					i32 highX = fromX;
					i32 highZ = fromZ;
					for (const u16 kind : _detailKinds) {
						for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
							for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
								WorkBlock& cover = CoverageAt(blockX, blockZ);
								bool saved = false;
								for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
									const f32* weights = print.values.data() + static_cast<size_t>(z - rect.firstZ) * print.width;
									f32* covered = cover.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
									for (i32 x = std::max(fromX, blockX * block); x <= std::min(toX, blockX * block + block - 1); ++x) {
										const f32 weight = weights[x - rect.firstX];
										if (weight <= 0.0f) {
											continue;
										}
										f32& coverage = covered[x - blockX * block];
										coverage = std::max(coverage, weight * _brush.opacity);
										const u8 reach = static_cast<u8>(std::lround(std::clamp(coverage, 0.0f, 1.0f) * 255.0f));
										const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
										const u8* density = FindPlane(*tile->data, StrokePlane::Details, kind);
										const u8 before = density ? density[at] : u8{0};
										u8 after = paint ? std::max(before, reach) : before;
										if (!paint && before != 0) {
											if (ref == ~0u) {
												ref = TileRef(tileX, tileZ);
											}
											const StrokeBlock& start = _undo.blocks[SaveBlock(*tile, ref, StrokePlane::Details, kind, x - tileX * cells, z - tileZ * cells)];
											saved = true;
											const size_t in = static_cast<size_t>(z - tileZ * cells - start.blockZ * block) * start.width + static_cast<size_t>(x - tileX * cells - start.blockX * block);
											after = static_cast<u8>(std::lround(static_cast<f32>(start.bytes[in]) * (1.0f - std::clamp(coverage, 0.0f, 1.0f))));
										}
										if (after == before) {
											continue;
										}
										if (!saved) {
											if (ref == ~0u) {
												ref = TileRef(tileX, tileZ);
											}
											SaveBlock(*tile, ref, StrokePlane::Details, kind, x - tileX * cells, z - tileZ * cells);
											saved = true;
										}
										MakePlane(*tile->data, StrokePlane::Details, kind, side * side)[at] = after;
										lowX = std::min(lowX, x);
										lowZ = std::min(lowZ, z);
										highX = std::max(highX, x);
										highZ = std::max(highZ, z);
									}
								}
							}
						}
					}
					if (lowX <= highX && lowZ <= highZ) {
						DropEmptyDetails(*tile->data);
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, lowX, lowZ, highX, highZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_DETAILS;
			NoteChange(StrokePlane::Details, rect, false);
		}
	}

	TerrainStroke::PaintBlock& TerrainStroke::PaintBlockAt(HotTile& tile, i32 tileX, i32 tileZ, u32 ref, u32 blockX, u32 blockZ) {
		const auto [found, made] = _paintIndex.try_emplace(PackBlock(ref, 0, blockX, blockZ), static_cast<u32>(_paint.size()));
		if (!made) {
			return *_paint[found->second];
		}
		const size_t side = _hot->GetSide();
		const u32 tilePages = _hot->GetGrid().tilePages;
		const u32 pageX = std::min(blockX * STROKE_BLOCK / PAGE_CELLS, tilePages - 1);
		const u32 pageZ = std::min(blockZ * STROKE_BLOCK / PAGE_CELLS, tilePages - 1);
		CheckCrowding(tile, tileX, tileZ, pageX, pageZ);
		MakePlane(*tile.data, StrokePlane::Weights, _params.layer, side * side);
		PaintBlock& paint = *_paint.emplace_back(std::make_unique<PaintBlock>());
		for (const TileLayerWeights& weights : tile.data->weights) {
			paint.chosen = weights.layer == _params.layer ? static_cast<u32>(paint.layers.size()) : paint.chosen;
			paint.layers.push_back(weights.layer);
		}
		for (const u16 layer : paint.layers) {
			paint.undo.push_back(SaveBlock(tile, ref, StrokePlane::Weights, layer, static_cast<i32>(blockX * STROKE_BLOCK), static_cast<i32>(blockZ * STROKE_BLOCK)));
		}
		return paint;
	}

	void TerrainStroke::CheckCrowding(const HotTile& tile, i32 tileX, i32 tileZ, u32 pageX, u32 pageZ) {
		const u32 tilePages = _hot->GetGrid().tilePages;
		const PageKey key{tileX * static_cast<i32>(tilePages) + static_cast<i32>(pageX), tileZ * static_cast<i32>(tilePages) + static_cast<i32>(pageZ), 0};
		const u64 place = PackPlace(key.x, key.z);
		if (std::find(_checkedPages.begin(), _checkedPages.end(), place) != _checkedPages.end()) {
			return;
		}
		_checkedPages.push_back(place);
		const size_t side = _hot->GetSide();
		u32 others = tile.data->weights.empty() && _params.layer != 0 ? 1u : 0u;
		bool chosen = tile.data->weights.empty() && _params.layer == 0;
		for (const TileLayerWeights& weights : tile.data->weights) {
			bool present = false;
			for (u32 z = pageZ * PAGE_CELLS; z <= (pageZ + 1) * PAGE_CELLS && !present; ++z) {
				const u8* row = weights.weights.data() + static_cast<size_t>(z) * side + pageX * PAGE_CELLS;
				present = std::any_of(row, row + PAGE_CELLS + 1, [](u8 value) { return value != 0; });
			}
			if (weights.layer == _params.layer) {
				chosen = chosen || present;
			} else if (present) {
				++others;
			}
		}
		if (!chosen && others >= PALETTE_SIZE) {
			_crowded.push_back(key);
		}
	}

	void TerrainStroke::ApplyPaint(const Footprint& print, const Rect& rect) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					if (!tile) {
						continue;
					}
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (fromX > toX || fromZ > toZ) {
						continue;
					}
					u32 ref = ~0u;
					i32 lowX = toX;
					i32 lowZ = toZ;
					i32 highX = fromX;
					i32 highZ = fromZ;
					for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
						for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
							WorkBlock& cover = CoverageAt(blockX, blockZ);
							const i32 localBlockX = blockX - tileX * cells / block;
							const i32 localBlockZ = blockZ - tileZ * cells / block;
							const u32 width = std::min(STROKE_BLOCK, static_cast<u32>(side) - static_cast<u32>(localBlockX) * STROKE_BLOCK);
							PaintBlock* paint = nullptr;
							for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
								const f32* weights = print.values.data() + static_cast<size_t>(z - rect.firstZ) * print.width;
								f32* covered = cover.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
								for (i32 x = std::max(fromX, blockX * block); x <= std::min(toX, blockX * block + block - 1); ++x) {
									const f32 weight = weights[x - rect.firstX];
									if (weight <= 0.0f) {
										continue;
									}
									f32& coverage = covered[x - blockX * block];
									coverage = std::max(coverage, weight * _brush.opacity);
									if (!paint) {
										if (ref == ~0u) {
											ref = TileRef(tileX, tileZ);
										}
										paint = &PaintBlockAt(*tile, tileX, tileZ, ref, static_cast<u32>(localBlockX), static_cast<u32>(localBlockZ));
										_paintPlanes.clear();
										for (const u16 layer : paint->layers) {
											_paintPlanes.push_back(FindWeights(*tile->data, layer)->weights.data());
										}
									}
									const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
									const size_t in = static_cast<size_t>(z - blockZ * block) * width + static_cast<size_t>(x - blockX * block);
									u32 others = 0;
									u32 largest = paint->chosen;
									for (u32 place = 0; place < paint->layers.size(); ++place) {
										const u8 before = _undo.blocks[paint->undo[place]].bytes[in];
										if (place != paint->chosen) {
											others += before;
											largest = largest == paint->chosen || before > _undo.blocks[paint->undo[largest]].bytes[in] ? place : largest;
										}
									}
									const u32 chosenBefore = _undo.blocks[paint->undo[paint->chosen]].bytes[in];
									const u32 target = others == 0 ? 255u : std::min(255u, chosenBefore + static_cast<u32>(std::lround(static_cast<f32>(255u - chosenBefore) * coverage)));
									const u32 rest = 255u - target;
									u32 given = 0;
									bool wrote = false;
									for (u32 place = 0; place < paint->layers.size(); ++place) {
										u32 value = target;
										if (place != paint->chosen) {
											value = others == 0 ? 0u : _undo.blocks[paint->undo[place]].bytes[in] * rest / others;
											given += value;
										}
										if (place == largest && place != paint->chosen) {
											continue;
										}
										wrote = _paintPlanes[place][at] != value || wrote;
										_paintPlanes[place][at] = static_cast<u8>(value);
									}
									if (largest != paint->chosen) {
										const u32 value = (others == 0 ? 0u : _undo.blocks[paint->undo[largest]].bytes[in] * rest / others) + (rest - given);
										wrote = _paintPlanes[largest][at] != value || wrote;
										_paintPlanes[largest][at] = static_cast<u8>(value);
									}
									if (!wrote) {
										continue;
									}
									lowX = std::min(lowX, x);
									lowZ = std::min(lowZ, z);
									highX = std::max(highX, x);
									highZ = std::max(highZ, z);
								}
							}
						}
					}
					if (lowX <= highX && lowZ <= highZ) {
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, lowX, lowZ, highX, highZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_WEIGHTS;
			NoteChange(StrokePlane::Weights, rect, false);
		}
	}

	void TerrainStroke::Dab(Vec2 position, f64 time) {
		if (_operation == StrokeOperation::Stamp && _dabs > 0) {
			return;
		}
		const f64 elapsed = std::max(time - _lastDab, 0.0);
		_lastDab = time;
		++_dabs;
		const TerrainGrid& grid = _hot->GetGrid();
		if (_brush.randomRotation) {
			_angle = NextRandom(_random) * 2.0f * std::numbers::pi_v<f32>;
		} else if (!_brush.followPath) {
			_angle = _brush.rotation;
		}
		const Footprint& print = _footprints.Get(_brush.shape, _brush.radius / grid.spacing, _angle);
		const i32 centerX = static_cast<i32>(std::floor(position.x / grid.spacing + 0.5f));
		const i32 centerZ = static_cast<i32>(std::floor(position.y / grid.spacing + 0.5f));
		Rect rect;
		rect.firstX = centerX + print.x;
		rect.firstZ = centerZ + print.z;
		rect.lastX = rect.firstX + static_cast<i32>(print.width) - 1;
		rect.lastZ = rect.firstZ + static_cast<i32>(print.height) - 1;
		const f32 strength = Strength(elapsed);
		if (strength == 0.0f || !HeatOver(rect)) {
			return;
		}
		if (IsHoleOperation(_operation)) {
			ApplyHoles(print, rect);
		} else if (_operation == StrokeOperation::PaintLayer) {
			ApplyPaint(print, rect);
		} else if (_operation == StrokeOperation::PaintDetail || _operation == StrokeOperation::EraseDetail || _operation == StrokeOperation::EraseDetails) {
			ApplyDetails(print, rect);
		} else if (_operation == StrokeOperation::PlaceTrees || _operation == StrokeOperation::RemoveTrees || _operation == StrokeOperation::RemoveTreeKind) {
			ApplyTrees(print, rect);
		} else {
			ApplyHeights(print, rect, strength);
		}
	}

	void TerrainStroke::SaveTrees(HotTile& tile, i32 tileX, i32 tileZ) {
		const u32 ref = TileRef(tileX, tileZ);
		for (const StrokeTrees& saved : _undo.trees) {
			if (saved.tile == ref) {
				return;
			}
		}
		StrokeTrees& saved = _undo.trees.emplace_back();
		saved.tile = ref;
		saved.trees = tile.data->trees;
	}

	TileTree TerrainStroke::MakeTree(f64 localX, f64 localZ, f64 tileCells) {
		TileTree tree;
		tree.kind = _params.tree;
		tree.x = static_cast<u16>(std::clamp(std::floor(localX / tileCells * 65536.0), 0.0, 65535.0));
		tree.z = static_cast<u16>(std::clamp(std::floor(localZ / tileCells * 65536.0), 0.0, 65535.0));
		tree.angle = _params.randomTreeRotation ? static_cast<u8>(std::min(NextRandom(_random) * 256.0f, 255.0f)) : u8{0};
		const f32 height = _params.treeHeight * (1.0f + (NextRandom(_random) * 2.0f - 1.0f) * _params.treeHeightRandom);
		const f32 width = _params.lockTreeWidth ? height : _params.treeWidth * (1.0f + (NextRandom(_random) * 2.0f - 1.0f) * _params.treeWidthRandom);
		tree.height = TreeScaleByte(height);
		tree.width = TreeScaleByte(width);
		const f32 shade = 1.0f - std::clamp(_params.treeColorVariation, 0.0f, 1.0f) * NextRandom(_random);
		const u8 tint = static_cast<u8>(std::lround(shade * 255.0f));
		tree.tint[0] = tint;
		tree.tint[1] = tint;
		tree.tint[2] = tint;
		return tree;
	}

	void TerrainStroke::ApplyTrees(const Footprint& print, const Rect& rect) {
		const TerrainGrid& grid = _hot->GetGrid();
		const i32 cells = static_cast<i32>(PAGE_CELLS * grid.tilePages);
		const f64 tileCells = static_cast<f64>(cells);
		const size_t side = _hot->GetSide();
		const auto weightAt = [&](f64 x, f64 z) {
			const i32 column = static_cast<i32>(std::floor(x + 0.5)) - rect.firstX;
			const i32 row = static_cast<i32>(std::floor(z + 0.5)) - rect.firstZ;
			if (column < 0 || row < 0 || column >= static_cast<i32>(print.width) || row >= static_cast<i32>(print.height)) {
				return 0.0f;
			}
			return print.values[static_cast<size_t>(row) * print.width + static_cast<size_t>(column)];
		};
		const auto placeOf = [&](const TileTree& tree, i32 tileX, i32 tileZ) {
			return Vec2(static_cast<f32>(tileX * cells + (tree.x + 0.5) / 65536.0 * tileCells), static_cast<f32>(tileZ * cells + (tree.z + 0.5) / 65536.0 * tileCells));
		};
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			if (_operation == StrokeOperation::PlaceTrees) {
				const f32 spacing = 10.0f / std::sqrt(std::max(_params.treeDensity, 0.01f)) / grid.spacing;
				const i32 reach = static_cast<i32>(std::ceil(spacing));
				_nearTrees.clear();
				for (i32 tileZ = FloorDivide(rect.firstZ - reach, cells); tileZ <= FloorDivide(rect.lastZ + reach, cells); ++tileZ) {
					for (i32 tileX = FloorDivide(rect.firstX - reach, cells); tileX <= FloorDivide(rect.lastX + reach, cells); ++tileX) {
						const HotTile* tile = _hot->Find(tileX, tileZ);
						for (size_t at = 0; tile && at < tile->data->trees.size(); ++at) {
							const Vec2 place = placeOf(tile->data->trees[at], tileX, tileZ);
							if (place.x >= rect.firstX - reach && place.x <= rect.lastX + reach && place.y >= rect.firstZ - reach && place.y <= rect.lastZ + reach) {
								_nearTrees.push_back(place);
							}
						}
					}
				}
				const f32 area = static_cast<f32>(print.width) * static_cast<f32>(print.height);
				const u32 attempts = static_cast<u32>(std::clamp(area / (spacing * spacing), 1.0f, 4096.0f));
				for (u32 attempt = 0; attempt < attempts; ++attempt) {
					const f64 x = rect.firstX + NextRandom(_random) * static_cast<f32>(print.width - 1);
					const f64 z = rect.firstZ + NextRandom(_random) * static_cast<f32>(print.height - 1);
					if (NextRandom(_random) >= weightAt(x, z) * _brush.opacity) {
						continue;
					}
					const Vec2 place(static_cast<f32>(x), static_cast<f32>(z));
					if (std::any_of(_nearTrees.begin(), _nearTrees.end(), [&](const Vec2& near) { return (near - place).LengthSquared() < spacing * spacing; })) {
						continue;
					}
					const i32 tileX = FloorDivide(static_cast<i32>(std::floor(x)), cells);
					const i32 tileZ = FloorDivide(static_cast<i32>(std::floor(z)), cells);
					HotTile* tile = _hot->Find(tileX, tileZ);
					if (!tile) {
						continue;
					}
					const f64 localX = x - tileX * cells;
					const f64 localZ = z - tileZ * cells;
					const size_t nearest = static_cast<size_t>(std::lround(localZ)) * side + static_cast<size_t>(std::lround(localX));
					if (!tile->data->holes.empty() && tile->data->holes[nearest] != 0) {
						continue;
					}
					SaveTrees(*tile, tileX, tileZ);
					tile->data->trees.push_back(MakeTree(localX, localZ, tileCells));
					_hot->MarkDirty(*tile);
					_nearTrees.push_back(place);
					changed = true;
				}
			} else {
				for (i32 tileZ = FloorDivide(rect.firstZ, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
					for (i32 tileX = FloorDivide(rect.firstX, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
						HotTile* tile = _hot->Find(tileX, tileZ);
						if (!tile) {
							continue;
						}
						const auto under = [&](const TileTree& tree) {
							const Vec2 place = placeOf(tree, tileX, tileZ);
							return weightAt(place.x, place.y) > 0.0f && (_operation == StrokeOperation::RemoveTrees || tree.kind == _params.tree);
						};
						if (std::none_of(tile->data->trees.begin(), tile->data->trees.end(), under)) {
							continue;
						}
						SaveTrees(*tile, tileX, tileZ);
						std::erase_if(tile->data->trees, under);
						_hot->MarkDirty(*tile);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			Grow(_undo.bounds, rect.firstX, rect.firstZ, rect.lastX, rect.lastZ);
			_undo.bounds.planes |= EDIT_TREES;
			NoteChange(StrokePlane::Trees, rect, false);
		}
	}

	bool TerrainStroke::MassPlaceTrees(std::span<const TileCoord> tiles, u32 count, bool keepExisting) {
		const TerrainGrid& grid = _hot->GetGrid();
		const i32 cells = static_cast<i32>(PAGE_CELLS * grid.tilePages);
		const size_t side = _hot->GetSide();
		_active = true;
		_undo = StrokeUndo{};
		Rect whole;
		whole.firstX = std::numeric_limits<i32>::max();
		whole.firstZ = std::numeric_limits<i32>::max();
		whole.lastX = std::numeric_limits<i32>::min();
		whole.lastZ = std::numeric_limits<i32>::min();
		for (const TileCoord& coord : tiles) {
			Rect rect{coord.x * cells, coord.z * cells, coord.x * cells + cells, coord.z * cells + cells};
			if (!HeatOver(rect)) {
				return false;
			}
			whole.firstX = std::min(whole.firstX, rect.firstX);
			whole.firstZ = std::min(whole.firstZ, rect.firstZ);
			whole.lastX = std::max(whole.lastX, rect.lastX);
			whole.lastZ = std::max(whole.lastZ, rect.lastZ);
		}
		if (tiles.empty()) {
			return true;
		}
		{
			std::unique_lock lock(_hot->GetMutex());
			for (const TileCoord& coord : tiles) {
				HotTile* tile = _hot->Find(coord.x, coord.z);
				if (!tile) {
					return false;
				}
				SaveTrees(*tile, coord.x, coord.z);
				if (!keepExisting) {
					tile->data->trees.clear();
				}
				_hot->MarkDirty(*tile);
			}
			for (u32 placed = 0; placed < count; ++placed) {
				const TileCoord& coord = tiles[std::min(static_cast<size_t>(NextRandom(_random) * static_cast<f32>(tiles.size())), tiles.size() - 1)];
				HotTile* tile = _hot->Find(coord.x, coord.z);
				const f64 localX = NextRandom(_random) * static_cast<f32>(cells);
				const f64 localZ = NextRandom(_random) * static_cast<f32>(cells);
				const size_t nearest = static_cast<size_t>(std::lround(localZ)) * side + static_cast<size_t>(std::lround(localX));
				if (!tile->data->holes.empty() && tile->data->holes[nearest] != 0) {
					continue;
				}
				tile->data->trees.push_back(MakeTree(localX, localZ, static_cast<f64>(cells)));
			}
		}
		Grow(_undo.bounds, whole.firstX, whole.firstZ, whole.lastX, whole.lastZ);
		_undo.bounds.planes |= EDIT_TREES;
		NoteChange(StrokePlane::Trees, whole, false);
		return true;
	}

	void TerrainStroke::Begin(Vec2 position, f64 time) {
		_active = true;
		_undo = StrokeUndo{};
		_at = position;
		_atTime = time;
		_lastDab = time - DAB_SECONDS;
		_pathSince = 0.0f;
		_angle = _brush.rotation;
		_dabs = 0;
		Dab(position, time);
	}

	void TerrainStroke::Advance(Vec2 position, f64 time) {
		const Vec2 from = _at;
		const f64 fromTime = _atTime;
		const Vec2 delta = position - from;
		const f32 length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
		const f64 span = std::max(time - fromTime, 0.0);
		const f32 step = std::max(_brush.spacing, 0.01f) * _brush.radius;
		_at = position;
		_atTime = std::max(time, fromTime);
		if (_brush.followPath && length > 1e-6f) {
			_angle = std::atan2(delta.y, delta.x);
		}
		if (length > JUMP_RADII * std::max(_brush.radius, 1e-3f)) {
			_pathSince = 0.0f;
			Dab(position, _atTime);
			return;
		}
		f32 travelled = 0.0f;
		for (u32 guard = 0; guard < MOST_DABS; ++guard) {
			const f64 clockAt = _lastDab + static_cast<f64>(DAB_SECONDS);
			const f32 need = step - _pathSince;
			const bool pathDab = length > 0.0f && travelled + need <= length;
			const f64 pathAt = !pathDab ? std::numeric_limits<f64>::infinity() : span > 0.0 ? fromTime + static_cast<f64>((travelled + need) / length) * span
																							: time;
			const bool clockDab = clockAt <= time;
			if (!pathDab && !clockDab) {
				_pathSince += length - travelled;
				return;
			}
			if (pathDab && pathAt <= clockAt) {
				travelled += need;
				Dab(from + delta * (travelled / length), pathAt);
			} else {
				const f32 reach = span > 0.0 ? static_cast<f32>((clockAt - fromTime) / span) * length : length;
				travelled = std::clamp(reach, travelled, length);
				Dab(length > 0.0f ? from + delta * (travelled / length) : from, clockAt);
			}
			_pathSince = 0.0f;
		}
	}

	void TerrainStroke::MoveTo(Vec2 position, f64 time) {
		if (_active) {
			Advance(position, time);
		}
	}

	void TerrainStroke::Hold(f64 time) {
		if (_active) {
			Advance(_at, time);
		}
	}

	bool TerrainStroke::FillTile(i32 tileX, i32 tileZ, f32 target) {
		if (_active || !_reader.Find(tileX, tileZ)) {
			return false;
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		Rect rect;
		rect.firstX = tileX * cells;
		rect.firstZ = tileZ * cells;
		rect.lastX = rect.firstX + cells;
		rect.lastZ = rect.firstZ + cells;
		const f32 value = std::clamp(target, 0.0f, MOST_STEPS);
		return FillRect(rect, [value](i32, i32) { return value; });
	}

	bool TerrainStroke::AssignHeights(const Grid<u16>& values) {
		if (_active || values.values.empty() || values.channels != 1) {
			return false;
		}
		Rect rect;
		rect.firstX = values.x;
		rect.firstZ = values.z;
		rect.lastX = values.x + static_cast<i32>(values.width) - 1;
		rect.lastZ = values.z + static_cast<i32>(values.height) - 1;
		return FillRect(rect, [&values](i32 x, i32 z) { return static_cast<f32>(*values.At(x, z)); });
	}

	bool TerrainStroke::FillRect(const Rect& rect, const std::function<f32(i32, i32)>& fill) {
		_active = true;
		_undo = StrokeUndo{};
		if (!HeatOver(rect)) {
			Cancel();
			return false;
		}
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			const i32 block = static_cast<i32>(STROKE_BLOCK);
			for (i32 blockZ = FloorDivide(rect.firstZ, block); blockZ <= FloorDivide(rect.lastZ, block); ++blockZ) {
				for (i32 blockX = FloorDivide(rect.firstX, block); blockX <= FloorDivide(rect.lastX, block); ++blockX) {
					WorkBlock& work = WorkBlockAt(blockX, blockZ);
					for (i32 z = std::max(rect.firstZ, blockZ * block); z <= std::min(rect.lastZ, blockZ * block + block - 1); ++z) {
						f32* row = work.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
						for (i32 x = std::max(rect.firstX, blockX * block); x <= std::min(rect.lastX, blockX * block + block - 1); ++x) {
							f32& sample = row[x - blockX * block];
							if (std::isnan(sample)) {
								sample = LoadSample(x, z);
							}
							if (!std::isnan(sample)) {
								sample = fill(x, z);
							}
						}
					}
				}
			}
			changed = WriteHeights(rect, nullptr);
		}
		if (changed) {
			NoteChange(StrokePlane::Heights, rect, false);
		}
		End();
		return true;
	}

	bool TerrainStroke::AssignWeights(std::span<const u16> layers, const Grid<u8>& values) {
		if (_active || layers.empty() || values.values.empty() || values.channels != layers.size()) {
			return false;
		}
		Rect rect;
		rect.firstX = values.x;
		rect.firstZ = values.z;
		rect.lastX = values.x + static_cast<i32>(values.width) - 1;
		rect.lastZ = values.z + static_cast<i32>(values.height) - 1;
		_active = true;
		_undo = StrokeUndo{};
		_params.layer = layers[0];
		if (!HeatOver(rect)) {
			Cancel();
			return false;
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		const u32 count = static_cast<u32>(layers.size());
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (!tile || fromX > toX || fromZ > toZ) {
						continue;
					}
					for (const u16 layer : layers) {
						MakeWeights(*tile->data, layer, side * side);
					}
					const u32 ref = TileRef(tileX, tileZ);
					bool wrote = false;
					for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
						for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
							const i32 localBlockX = blockX - tileX * cells / block;
							const i32 localBlockZ = blockZ - tileZ * cells / block;
							const u32 width = std::min(STROKE_BLOCK, static_cast<u32>(side) - static_cast<u32>(localBlockX) * STROKE_BLOCK);
							PaintBlock& paint = PaintBlockAt(*tile, tileX, tileZ, ref, static_cast<u32>(localBlockX), static_cast<u32>(localBlockZ));
							Vector<u8*> planes{GetMemoryResource(MemTag::Editor)};
							Vector<u32> places(count, 0u, GetMemoryResource(MemTag::Editor));
							Vector<u8> before(paint.layers.size(), u8{0}, GetMemoryResource(MemTag::Editor));
							Vector<u8> after(paint.layers.size(), u8{0}, GetMemoryResource(MemTag::Editor));
							for (u32 place = 0; place < paint.layers.size(); ++place) {
								planes.push_back(FindWeights(*tile->data, paint.layers[place])->weights.data());
								for (u32 channel = 0; channel < count; ++channel) {
									places[channel] = paint.layers[place] == layers[channel] ? place : places[channel];
								}
							}
							for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
								for (i32 x = std::max(fromX, blockX * block); x <= std::min(toX, blockX * block + block - 1); ++x) {
									const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
									const size_t in = static_cast<size_t>(z - blockZ * block) * width + static_cast<size_t>(x - blockX * block);
									for (u32 place = 0; place < paint.layers.size(); ++place) {
										before[place] = _undo.blocks[paint.undo[place]].bytes[in];
									}
									if (!MixWeights(std::span<const u8>(values.At(x, z), count), places, before, after)) {
										continue;
									}
									for (u32 place = 0; place < paint.layers.size(); ++place) {
										wrote = planes[place][at] != after[place] || wrote;
										planes[place][at] = after[place];
									}
								}
							}
						}
					}
					if (wrote) {
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, fromX, fromZ, toX, toZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_WEIGHTS;
			NoteChange(StrokePlane::Weights, rect, false);
		}
		End();
		return true;
	}

	bool TerrainStroke::AssignHoles(const Grid<u8>& values) {
		if (_active || values.values.empty() || values.channels != 1) {
			return false;
		}
		Rect rect;
		rect.firstX = values.x;
		rect.firstZ = values.z;
		rect.lastX = values.x + static_cast<i32>(values.width) - 1;
		rect.lastZ = values.z + static_cast<i32>(values.height) - 1;
		_active = true;
		_undo = StrokeUndo{};
		if (!HeatOver(rect)) {
			Cancel();
			return false;
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (!tile || fromX > toX || fromZ > toZ) {
						continue;
					}
					u32 ref = ~0u;
					bool wrote = false;
					for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
						for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
							bool saved = false;
							for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
								for (i32 x = std::max(fromX, blockX * block); x <= std::min(toX, blockX * block + block - 1); ++x) {
									const u8 wanted = *values.At(x, z) != 0 ? HOLE : u8{0};
									const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
									const u8* holes = FindPlane(*tile->data, StrokePlane::Holes, 0);
									if ((holes ? holes[at] : u8{0}) == wanted) {
										continue;
									}
									if (!saved) {
										if (ref == ~0u) {
											ref = TileRef(tileX, tileZ);
										}
										SaveBlock(*tile, ref, StrokePlane::Holes, 0, x - tileX * cells, z - tileZ * cells);
										saved = true;
									}
									MakePlane(*tile->data, StrokePlane::Holes, 0, side * side)[at] = wanted;
									wrote = true;
								}
							}
						}
					}
					if (wrote) {
						DropEmptyHoles(*tile->data);
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, fromX, fromZ, toX, toZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_WEIGHTS;
			NoteChange(StrokePlane::Holes, rect, false);
		}
		End();
		return true;
	}

	bool TerrainStroke::AssignDetails(u16 kind, const Grid<u8>& values) {
		if (_active || values.values.empty() || values.channels != 1) {
			return false;
		}
		Rect rect;
		rect.firstX = values.x;
		rect.firstZ = values.z;
		rect.lastX = values.x + static_cast<i32>(values.width) - 1;
		rect.lastZ = values.z + static_cast<i32>(values.height) - 1;
		_active = true;
		_undo = StrokeUndo{};
		if (!HeatOver(rect)) {
			Cancel();
			return false;
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 tileZ = FloorDivide(rect.firstZ - 1, cells); tileZ <= FloorDivide(rect.lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(rect.firstX - 1, cells); tileX <= FloorDivide(rect.lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					const i32 fromX = std::max(rect.firstX, tileX * cells);
					const i32 toX = std::min(rect.lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(rect.firstZ, tileZ * cells);
					const i32 toZ = std::min(rect.lastZ, (tileZ + 1) * cells);
					if (!tile || fromX > toX || fromZ > toZ) {
						continue;
					}
					u32 ref = ~0u;
					bool wrote = false;
					for (i32 blockZ = FloorDivide(fromZ, block); blockZ <= FloorDivide(toZ, block); ++blockZ) {
						for (i32 blockX = FloorDivide(fromX, block); blockX <= FloorDivide(toX, block); ++blockX) {
							bool saved = false;
							for (i32 z = std::max(fromZ, blockZ * block); z <= std::min(toZ, blockZ * block + block - 1); ++z) {
								for (i32 x = std::max(fromX, blockX * block); x <= std::min(toX, blockX * block + block - 1); ++x) {
									const u8 wanted = *values.At(x, z);
									const size_t at = static_cast<size_t>(z - tileZ * cells) * side + static_cast<size_t>(x - tileX * cells);
									const u8* density = FindPlane(*tile->data, StrokePlane::Details, kind);
									if ((density ? density[at] : u8{0}) == wanted) {
										continue;
									}
									if (!saved) {
										if (ref == ~0u) {
											ref = TileRef(tileX, tileZ);
										}
										SaveBlock(*tile, ref, StrokePlane::Details, kind, x - tileX * cells, z - tileZ * cells);
										saved = true;
									}
									MakePlane(*tile->data, StrokePlane::Details, kind, side * side)[at] = wanted;
									wrote = true;
								}
							}
						}
					}
					if (wrote) {
						DropEmptyDetails(*tile->data);
						_hot->MarkDirty(*tile);
						Grow(_undo.bounds, fromX, fromZ, toX, toZ);
						changed = true;
					}
				}
			}
		}
		if (changed) {
			_undo.bounds.planes |= EDIT_DETAILS;
			NoteChange(StrokePlane::Details, rect, false);
		}
		End();
		return true;
	}

	void TerrainStroke::End() {
		if (!_active) {
			return;
		}
		_active = false;
		Clear();
		{
			std::unique_lock lock(_hot->GetMutex());
			_hot->RefinePatches();
			if (_operation == StrokeOperation::PaintLayer || (_undo.bounds.planes & EDIT_WEIGHTS) != 0) {
				for (const StrokeTileRef& ref : _undo.tiles) {
					if (HotTile* tile = _hot->Find(ref.x, ref.z)) {
						DropEmptyPlanes(*tile->data);
					}
				}
			}
		}
		if (_operation == StrokeOperation::PaintLayer && _undo.bounds.firstX > _undo.bounds.lastX) {
			_undo = StrokeUndo{};
		}
		if (!_undo.IsEmpty()) {
			PageEdit edit = _undo.bounds;
			edit.final = true;
			_hot->NoteEdit(edit);
		}
	}

	void TerrainStroke::Cancel() {
		if (!_active) {
			return;
		}
		_active = false;
		if (!_undo.IsEmpty()) {
			str error;
			if (!SwapStrokeBlocks(*_hot, _undo, error)) {
				SLT_LOG_WARN("Terrain", "a cancelled stroke couldn't be put back: {}", error);
			}
		}
		_undo = StrokeUndo{};
		Clear();
	}

} // namespace Shalltear::TerrainTools
