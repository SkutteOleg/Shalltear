#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Derive/Derive.h"
#include "Derive/PageTextures.h"
#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "TerrainToolsAPI.h"
#include "Tiles/TileFile.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

namespace Shalltear::TerrainTools {

	struct TileFile {
		i32 x = 0;
		i32 z = 0;
		Path path;
	};

	inline constexpr u16 HOLE_PLANE = 0xFFFF;

	struct DecodedTile {
		i32 x = 0;
		i32 z = 0;
		Vector<u16> heights{GetMemoryResource(MemTag::Editor)};
		TilePatches patches;
		Vector<TileLayerWeights> weights{GetMemoryResource(MemTag::Editor)};
		Vector<u8> holes{GetMemoryResource(MemTag::Editor)};
	};

	class SHALLTEAR_TERRAINTOOLS_API TileReader {
	public:
		TileReader(const TerrainImpl::TerrainGrid& grid, std::span<const TileFile> tiles, u32 capacity);

		TileReader(const TileReader&) = delete;
		TileReader& operator=(const TileReader&) = delete;

		const TerrainImpl::TerrainGrid& GetGrid() const { return _grid; }
		std::span<const TerrainImpl::TileCoord> GetCoords() const { return _coords; }
		const TileFile* Find(i32 tileX, i32 tileZ) const;

		// null when tile can't be read (reason in outError)
		// shared samples taken from the 1st tile by z, then x
		std::shared_ptr<const DecodedTile> Get(i32 tileX, i32 tileZ, str& outError);

		// absent tiles' samples copied from nearest present sample
		bool ReadHeights(const SampleRect& rect, Grid<u16>& out, str& outError);
		// layer or HOLE_PLANE
		bool ReadPlane(const SampleRect& rect, u16 plane, Grid<u8>& out, str& outError);
		// sorted, HOLE_PLANE last when a tile has holes
		bool ListPlanes(const SampleRect& rect, Vector<u16>& out, str& outError);

		u64 GetLoads() const { return _loads.load(std::memory_order_relaxed); }
		u64 GetLoadsOnOwnerThread() const { return _ownerLoads.load(std::memory_order_relaxed); }
	private:
		struct Slot {
			std::shared_ptr<const DecodedTile> tile;
			u64 used = 0;
		};

		// raw file samples, empty for an unreadable tile
		struct Edges {
			Vector<u16> lastRow{GetMemoryResource(MemTag::Editor)};
			Vector<u16> lastColumn{GetMemoryResource(MemTag::Editor)};
		};

		struct Loaded {
			i32 x = 0;
			i32 z = 0;
			TileData data;
		};

		void CountLoad();
		const Edges* KeepEdges(i32 tileX, i32 tileZ, std::span<const u16> heights);
		const Edges* FindEdges(i32 tileX, i32 tileZ);
		void TakeSharedSamples(i32 tileX, i32 tileZ, Vector<u16>& heights);
		bool TakeLoaded(i32 tileX, i32 tileZ, TileData& out);
		template <typename Visit>
		bool ForEachTile(const SampleRect& rect, bool firstLast, str& outError, Visit&& visit);

		TerrainImpl::TerrainGrid _grid;
		Vector<TileFile> _files{GetMemoryResource(MemTag::Editor)};
		Vector<TerrainImpl::TileCoord> _coords{GetMemoryResource(MemTag::Editor)};
		std::thread::id _owner;
		u32 _capacity = 1;
		std::mutex _mutex;
		Vector<Slot> _slots{GetMemoryResource(MemTag::Editor)};
		HashMap<u64, Edges> _edges{GetMemoryResource(MemTag::Editor)};
		Vector<Loaded> _loaded{GetMemoryResource(MemTag::Editor)};
		Vector<std::pair<u64, u64>> _reported{GetMemoryResource(MemTag::Editor)};
		u64 _clock = 0;
		std::atomic<u64> _loads{0};
		std::atomic<u64> _ownerLoads{0};
	};

	inline constexpr i32 FloorDivide(i32 value, i32 divisor) {
		const i32 quotient = value / divisor;
		return quotient * divisor > value ? quotient - 1 : quotient;
	}

} // namespace Shalltear::TerrainTools
