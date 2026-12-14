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

#include <functional>
#include <memory>

namespace Shalltear::TerrainTools {

	inline constexpr u32 STROKE_BLOCK = TILE_PLANE_BLOCK;

	enum class StrokeOperation : u8 {
		Raise,
		Lower,
		SetHeight,
		Smooth,
		Stamp,
		PaintHoles,
		FillHoles,
		PaintLayer,
		PaintDetail,
		EraseDetail,
		EraseDetails,
		PlaceTrees,
		RemoveTrees,
		RemoveTreeKind,
	};

	enum class StrokePlane : u8 {
		Heights,
		Holes,
		Weights,
		Details,
		Trees,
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

	// heights in steps over grid's heightBase
	struct StrokeParams {
		f32 target = 0.0f;
		f32 blurDirection = 0.0f;
		f32 stampHeight = 0.0f;
		f32 stampBase = 0.0f;
		f32 maxToAdd = 1.0f;
		bool subtract = false;
		u16 layer = 0;
		u16 detail = 0;
		u16 tree = 0;
		// trees per 100 m2 at opacity 1
		f32 treeDensity = 10.0f;
		f32 treeHeight = 1.0f;
		f32 treeHeightRandom = 0.2f;
		f32 treeWidth = 1.0f;
		f32 treeWidthRandom = 0.2f;
		f32 treeColorVariation = 0.1f;
		bool lockTreeWidth = true;
		bool randomTreeRotation = true;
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
		StrokePlane plane = StrokePlane::Heights;
		u16 layer = 0;
		u16 blockX = 0;
		u16 blockZ = 0;
		u16 width = 0;
		u16 height = 0;
		// samples of plane's type, rows 1st
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
	};

	struct StrokeTrees {
		// place in StrokeUndo::tiles
		u32 tile = 0;
		Vector<TileTree> trees{GetMemoryResource(MemTag::Editor)};
	};

	// changed tile blocks, values from before stroke until swapped
	struct StrokeUndo {
		Vector<StrokeTileRef> tiles{GetMemoryResource(MemTag::Editor)};
		Vector<StrokeBlock> blocks{GetMemoryResource(MemTag::Editor)};
		Vector<StrokeTrees> trees{GetMemoryResource(MemTag::Editor)};
		TerrainImpl::PageEdit bounds;

		bool IsEmpty() const { return blocks.empty() && trees.empty(); }
		SHALLTEAR_TERRAINTOOLS_API u64 GetBytes() const;
	};

	SHALLTEAR_TERRAINTOOLS_API bool SwapStrokeBlocks(HotTileSet& hot, StrokeUndo& undo, str& outError);

	class SHALLTEAR_TERRAINTOOLS_API TerrainStroke {
	public:
		TerrainStroke(std::shared_ptr<HotTileSet> hot, TileReader& reader, StrokeOperation operation, const StrokeBrush& brush, const StrokeParams& params = {},
					  u64 seed = 1);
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

		// each sample of tile set to target, shared edges included
		bool FillTile(i32 tileX, i32 tileZ, f32 target);
		bool AssignHeights(const Grid<u16>& values);
		// channel c of values is layers[c], other layers scaled to fill
		bool AssignWeights(std::span<const u16> layers, const Grid<u8>& values);
		bool AssignHoles(const Grid<u8>& values);
		bool AssignDetails(u16 kind, const Grid<u8>& values);
		// count trees spread over tiles
		bool MassPlaceTrees(std::span<const TerrainImpl::TileCoord> tiles, u32 count, bool keepExisting);

		// valid after End
		StrokeUndo& GetUndo() { return _undo; }
		u32 GetDabCount() const { return _dabs; }
		bool HitLimit() const { return _limited; }
		const str& GetError() const { return _error; }
		const TerrainImpl::PageEdit& GetBounds() const { return _undo.bounds; }
		u32 GetFootprintBuilds() const { return _footprints.GetBuilds(); }
		// level 0 pages given a 9th layer since last call
		Vector<TerrainImpl::PageKey> TakeCrowdedPages();
	private:
		struct WorkBlock {
			f32 values[STROKE_BLOCK * STROKE_BLOCK];
		};

		struct PaintBlock {
			Vector<u16> layers{GetMemoryResource(MemTag::Editor)};
			Vector<u32> undo{GetMemoryResource(MemTag::Editor)};
			u32 chosen = 0;
		};

		struct Rect {
			i32 firstX = 0;
			i32 firstZ = 0;
			i32 lastX = -1;
			i32 lastZ = -1;
		};

		void Dab(Vec2 position, f64 time);
		void Advance(Vec2 position, f64 time);
		f32 Strength(f64 elapsed) const;
		void ApplyHeights(const Footprint& print, const Rect& rect, f32 strength);
		bool SmoothNeighborhood(const Rect& rect, i32 reach);
		void ApplyHoles(const Footprint& print, const Rect& rect);
		void ApplyDetails(const Footprint& print, const Rect& rect);
		void ApplyTrees(const Footprint& print, const Rect& rect);
		void SaveTrees(HotTile& tile, i32 tileX, i32 tileZ);
		TileTree MakeTree(f64 localX, f64 localZ, f64 tileCells);
		void ApplyPaint(const Footprint& print, const Rect& rect);
		PaintBlock& PaintBlockAt(HotTile& tile, i32 tileX, i32 tileZ, u32 ref, u32 blockX, u32 blockZ);
		void CheckCrowding(const HotTile& tile, i32 tileX, i32 tileZ, u32 pageX, u32 pageZ);
		bool WriteHeights(const Rect& rect, const Footprint* print);
		bool FillRect(const Rect& rect, const std::function<f32(i32, i32)>& value);
		bool HeatOver(const Rect& rect);
		WorkBlock& WorkBlockAt(i32 blockX, i32 blockZ);
		f32 LoadSample(i32 x, i32 z);
		WorkBlock& CoverageAt(i32 blockX, i32 blockZ);
		u32 TileRef(i32 tileX, i32 tileZ);
		u32 SaveBlock(HotTile& tile, u32 ref, StrokePlane plane, u16 layer, i32 localX, i32 localZ);
		void NoteChange(StrokePlane plane, const Rect& rect, bool final);
		void Release();
		void Clear();

		std::shared_ptr<HotTileSet> _hot;
		TileReader& _reader;
		StrokeOperation _operation;
		StrokeBrush _brush;
		StrokeParams _params;
		FootprintCache _footprints;
		HashMap<u64, u32> _blockIndex{GetMemoryResource(MemTag::Editor)};
		Vector<std::unique_ptr<WorkBlock>> _blocks{GetMemoryResource(MemTag::Editor)};
		HashMap<u64, u32> _coverageIndex{GetMemoryResource(MemTag::Editor)};
		Vector<std::unique_ptr<WorkBlock>> _coverage{GetMemoryResource(MemTag::Editor)};
		HashMap<u64, u32> _savedIndex{GetMemoryResource(MemTag::Editor)};
		HashMap<u64, u32> _paintIndex{GetMemoryResource(MemTag::Editor)};
		Vector<std::unique_ptr<PaintBlock>> _paint{GetMemoryResource(MemTag::Editor)};
		Vector<u8*> _paintPlanes{GetMemoryResource(MemTag::Editor)};
		Vector<u16> _detailKinds{GetMemoryResource(MemTag::Editor)};
		Vector<Vec2> _nearTrees{GetMemoryResource(MemTag::Editor)};
		Vector<u64> _checkedPages{GetMemoryResource(MemTag::Editor)};
		Vector<TerrainImpl::PageKey> _crowded{GetMemoryResource(MemTag::Editor)};
		Vector<TerrainImpl::TileCoord> _held{GetMemoryResource(MemTag::Editor)};
		Grid<u16> _around;
		Vector<f32> _mean{GetMemoryResource(MemTag::Editor)};
		Vector<f64> _sums{GetMemoryResource(MemTag::Editor)};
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
