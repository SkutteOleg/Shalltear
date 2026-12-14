#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Edit/HotTiles.h"
#include "Edit/TerrainEditOps.h"
#include "Pages/PageSource.h"
#include "Sources/TileReader.h"
#include "TerrainToolsAPI.h"
#include "Tiles/TileFile.h"

#include <memory>

namespace Shalltear::TerrainTools {

	inline constexpr u32 STROKE_BLOCK = TILE_PLANE_BLOCK;

	enum class StrokeOperation : u8 {
		Raise,
		Lower,
	};

	struct StrokeBrush {
		BrushShape shape;
		f32 radius = 12.5f;
		f32 opacity = 1.0f;
		// path between dabs as a part of radius
		f32 spacing = 0.25f;
		// rads
		f32 rotation = 0.0f;
		bool randomRotation = false;
		bool followPath = false;
	};

	struct StrokeTileRef {
		i32 x = 0;
		i32 z = 0;
		Path path;
		Guid asset;
	};

	struct StrokeBlock {
		// place in StrokeUndo::tiles
		u32 tile = 0;
		u16 blockX = 0;
		u16 blockZ = 0;
		u16 width = 0;
		u16 height = 0;
		Vector<u16> values{GetMemoryResource(MemTag::Editor)};
	};

	// changed tile blocks, values from before stroke until swapped
	struct StrokeUndo {
		Vector<StrokeTileRef> tiles{GetMemoryResource(MemTag::Editor)};
		Vector<StrokeBlock> blocks{GetMemoryResource(MemTag::Editor)};
		TerrainImpl::PageEdit bounds;

		bool IsEmpty() const { return blocks.empty(); }
		SHALLTEAR_TERRAINTOOLS_API u64 GetBytes() const;
	};

	SHALLTEAR_TERRAINTOOLS_API bool SwapStrokeBlocks(HotTileSet& hot, StrokeUndo& undo, str& outError);

	class SHALLTEAR_TERRAINTOOLS_API TerrainStroke {
	public:
		TerrainStroke(std::shared_ptr<HotTileSet> hot, TileReader& reader, StrokeOperation operation, const StrokeBrush& brush, u64 seed = 1);
		~TerrainStroke();

		TerrainStroke(const TerrainStroke&) = delete;
		TerrainStroke& operator=(const TerrainStroke&) = delete;

		// terrain-local x/z, times from same clock
		void Begin(Vec2 position, f64 time);
		void MoveTo(Vec2 position, f64 time);
		void Hold(f64 time);
		void SetOperation(StrokeOperation operation) { _operation = operation; }
		void End();
		void Cancel();
		bool IsActive() const { return _active; }

		// valid after End
		StrokeUndo& GetUndo() { return _undo; }
		u32 GetDabCount() const { return _dabs; }
		bool HitLimit() const { return _limited; }
		const str& GetError() const { return _error; }
		const TerrainImpl::PageEdit& GetBounds() const { return _undo.bounds; }
		u32 GetFootprintBuilds() const { return _footprints.GetBuilds(); }
	private:
		struct WorkBlock {
			f32 values[STROKE_BLOCK * STROKE_BLOCK];
		};

		void Dab(Vec2 position, f64 time);
		void Advance(Vec2 position, f64 time);
		bool HeatOver(i32 firstX, i32 firstZ, i32 lastX, i32 lastZ);
		WorkBlock& WorkBlockAt(i32 blockX, i32 blockZ);
		f32 LoadSample(i32 x, i32 z);
		u32 TileRef(i32 tileX, i32 tileZ);
		void SaveBlock(HotTile& tile, u32 ref, i32 localX, i32 localZ);
		void Release();

		std::shared_ptr<HotTileSet> _hot;
		TileReader& _reader;
		StrokeOperation _operation;
		StrokeBrush _brush;
		FootprintCache _footprints;
		HashMap<u64, u32> _blockIndex{GetMemoryResource(MemTag::Editor)};
		Vector<std::unique_ptr<WorkBlock>> _blocks{GetMemoryResource(MemTag::Editor)};
		HashMap<u64, u32> _savedIndex{GetMemoryResource(MemTag::Editor)};
		Vector<TerrainImpl::TileCoord> _held{GetMemoryResource(MemTag::Editor)};
		StrokeUndo _undo;
		Vec2 _at{};
		f64 _atTime = 0.0;
		f64 _lastDab = 0.0;
		f32 _pathSince = 0.0f;
		f32 _angle = 0.0f;
		u64 _random = 1;
		u32 _dabs = 0;
		bool _active = false;
		bool _limited = false;
		str _error;
	};

} // namespace Shalltear::TerrainTools
