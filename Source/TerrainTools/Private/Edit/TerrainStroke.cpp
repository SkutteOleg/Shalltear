#include "Edit/TerrainStroke.h"

#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		// longer cursor move = jump (path not filled)
		constexpr f32 JUMP_RADII = 64.0f;
		constexpr u32 MOST_DABS = 100000;

		u64 PackPlace(i32 x, i32 z) {
			return (static_cast<u64>(static_cast<u32>(z)) << 32) | static_cast<u32>(x);
		}

		u64 PackBlock(u32 tile, u32 blockX, u32 blockZ) {
			return (static_cast<u64>(tile) << 40) | (static_cast<u64>(blockZ) << 20) | blockX;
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

	} // anonymous namespace

	u64 StrokeUndo::GetBytes() const {
		u64 bytes = sizeof(StrokeUndo) + tiles.size() * sizeof(StrokeTileRef);
		for (const StrokeBlock& block : blocks) {
			bytes += sizeof(StrokeBlock) + block.values.size() * sizeof(u16);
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
		{
			std::unique_lock lock(hot.GetMutex());
			for (StrokeBlock& block : undo.blocks) {
				const StrokeTileRef& ref = undo.tiles[block.tile];
				HotTile* tile = hot.Find(ref.x, ref.z);
				u16* heights = tile->data->heights.data();
				const u32 x0 = static_cast<u32>(block.blockX) * STROKE_BLOCK;
				const u32 z0 = static_cast<u32>(block.blockZ) * STROKE_BLOCK;
				for (u32 z = 0; z < block.height; ++z) {
					for (u32 x = 0; x < block.width; ++x) {
						std::swap(heights[(z0 + z) * side + x0 + x], block.values[static_cast<size_t>(z) * block.width + x]);
					}
				}
				hot.MarkHeights(*tile, static_cast<i32>(x0), static_cast<i32>(z0), static_cast<i32>(x0 + block.width) - 1,
								static_cast<i32>(z0 + block.height) - 1);
			}
			hot.RefinePatches();
		}
		PageEdit edit = undo.bounds;
		edit.planes = EDIT_HEIGHTS;
		edit.final = true;
		hot.NoteEdit(edit);
		return true;
	}

	TerrainStroke::TerrainStroke(std::shared_ptr<HotTileSet> hot, TileReader& reader, StrokeOperation operation, const StrokeBrush& brush, u64 seed)
		: _hot(std::move(hot)), _reader(reader), _operation(operation), _brush(brush), _random(seed != 0 ? seed : 1) {}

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

	bool TerrainStroke::HeatOver(i32 firstX, i32 firstZ, i32 lastX, i32 lastZ) {
		const i32 cells = static_cast<i32>(PAGE_CELLS * _hot->GetGrid().tilePages);
		for (i32 tileZ = FloorDivide(firstZ - 1, cells); tileZ <= FloorDivide(lastZ, cells); ++tileZ) {
			for (i32 tileX = FloorDivide(firstX - 1, cells); tileX <= FloorDivide(lastX, cells); ++tileX) {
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

	void TerrainStroke::SaveBlock(HotTile& tile, u32 ref, i32 localX, i32 localZ) {
		const u32 blockX = static_cast<u32>(localX) / STROKE_BLOCK;
		const u32 blockZ = static_cast<u32>(localZ) / STROKE_BLOCK;
		if (!_savedIndex.try_emplace(PackBlock(ref, blockX, blockZ), static_cast<u32>(_undo.blocks.size())).second) {
			return;
		}
		const u32 side = _hot->GetSide();
		StrokeBlock& block = _undo.blocks.emplace_back();
		block.tile = ref;
		block.blockX = static_cast<u16>(blockX);
		block.blockZ = static_cast<u16>(blockZ);
		block.width = static_cast<u16>(std::min(STROKE_BLOCK, side - blockX * STROKE_BLOCK));
		block.height = static_cast<u16>(std::min(STROKE_BLOCK, side - blockZ * STROKE_BLOCK));
		block.values.resize(static_cast<size_t>(block.width) * block.height);
		const u16* heights = tile.data->heights.data();
		for (u32 z = 0; z < block.height; ++z) {
			std::copy_n(heights + static_cast<size_t>(blockZ * STROKE_BLOCK + z) * side + blockX * STROKE_BLOCK, block.width,
						block.values.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z) * block.width));
		}
	}

	void TerrainStroke::Dab(Vec2 position, f64 time) {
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
		const i32 firstX = centerX + print.x;
		const i32 firstZ = centerZ + print.z;
		const i32 lastX = firstX + static_cast<i32>(print.width) - 1;
		const i32 lastZ = firstZ + static_cast<i32>(print.height) - 1;
		const f32 sign = _operation == StrokeOperation::Lower ? -1.0f : 1.0f;
		const f32 amount = sign * static_cast<f32>(RAISE_RATE * _brush.radius * elapsed) * _brush.opacity / grid.heightStep;
		if (amount == 0.0f || !HeatOver(firstX, firstZ, lastX, lastZ)) {
			return;
		}
		const i32 cells = static_cast<i32>(PAGE_CELLS * grid.tilePages);
		const size_t side = _hot->GetSide();
		const i32 block = static_cast<i32>(STROKE_BLOCK);
		bool changed = false;
		{
			std::unique_lock lock(_hot->GetMutex());
			for (i32 blockZ = FloorDivide(firstZ, block); blockZ <= FloorDivide(lastZ, block); ++blockZ) {
				for (i32 blockX = FloorDivide(firstX, block); blockX <= FloorDivide(lastX, block); ++blockX) {
					WorkBlock& work = WorkBlockAt(blockX, blockZ);
					const i32 fromX = std::max(firstX, blockX * block);
					const i32 toX = std::min(lastX, blockX * block + block - 1);
					for (i32 z = std::max(firstZ, blockZ * block); z <= std::min(lastZ, blockZ * block + block - 1); ++z) {
						const f32* weights = print.values.data() + static_cast<size_t>(z - firstZ) * print.width;
						f32* row = work.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
						for (i32 x = fromX; x <= toX; ++x) {
							const f32 weight = weights[x - firstX];
							f32& value = row[x - blockX * block];
							if (weight > 0.0f && std::isnan(value)) {
								value = LoadSample(x, z);
							}
							if (weight > 0.0f && !std::isnan(value)) {
								value = std::clamp(value + amount * weight, 0.0f, 65535.0f);
							}
						}
					}
				}
			}
			for (i32 tileZ = FloorDivide(firstZ - 1, cells); tileZ <= FloorDivide(lastZ, cells); ++tileZ) {
				for (i32 tileX = FloorDivide(firstX - 1, cells); tileX <= FloorDivide(lastX, cells); ++tileX) {
					HotTile* tile = _hot->Find(tileX, tileZ);
					if (!tile) {
						continue;
					}
					const i32 fromX = std::max(firstX, tileX * cells);
					const i32 toX = std::min(lastX, (tileX + 1) * cells);
					const i32 fromZ = std::max(firstZ, tileZ * cells);
					const i32 toZ = std::min(lastZ, (tileZ + 1) * cells);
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
								const f32* weights = print.values.data() + static_cast<size_t>(z - firstZ) * print.width;
								const f32* row = work.values + static_cast<size_t>(z - blockZ * block) * STROKE_BLOCK;
								u16* samples = heights + static_cast<size_t>(z - tileZ * cells) * side;
								for (i32 x = rowFromX; x <= rowToX; ++x) {
									const f32 value = row[x - blockX * block];
									if (weights[x - firstX] <= 0.0f || std::isnan(value)) {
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
										SaveBlock(*tile, ref, x - tileX * cells, z - tileZ * cells);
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
		}
		if (changed) {
			PageEdit edit;
			edit.firstX = firstX;
			edit.firstZ = firstZ;
			edit.lastX = lastX;
			edit.lastZ = lastZ;
			edit.planes = EDIT_HEIGHTS;
			_hot->NoteEdit(edit);
		}
	}

	void TerrainStroke::Begin(Vec2 position, f64 time) {
		_active = true;
		_undo = StrokeUndo{};
		_undo.bounds.planes = EDIT_HEIGHTS;
		_at = position;
		_atTime = time;
		_lastDab = time - DAB_SECONDS;
		_pathSince = 0.0f;
		_angle = _brush.rotation;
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

	void TerrainStroke::End() {
		if (!_active) {
			return;
		}
		_active = false;
		Release();
		_blocks.clear();
		_blockIndex.clear();
		_savedIndex.clear();
		{
			std::unique_lock lock(_hot->GetMutex());
			_hot->RefinePatches();
		}
		if (!_undo.IsEmpty()) {
			PageEdit edit = _undo.bounds;
			edit.planes = EDIT_HEIGHTS;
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
		Release();
		_blocks.clear();
		_blockIndex.clear();
		_savedIndex.clear();
	}

} // namespace Shalltear::TerrainTools
