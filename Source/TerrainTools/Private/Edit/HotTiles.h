#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageSource.h"
#include "Sources/TileReader.h"
#include "TerrainToolsAPI.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	inline constexpr u32 KEPT_EDITS = 4096;

	struct HotTile {
		i32 x = 0;
		i32 z = 0;
		Guid asset;
		Path path;
		std::shared_ptr<DecodedTile> data;
		u32 strokes = 0;
		bool dirty = false;
		// tile-local samples under rough patches
		SampleRect rough{0, 0, -1, -1};
	};

	class SHALLTEAR_TERRAINTOOLS_API HotTileSet {
	public:
		explicit HotTileSet(const TerrainImpl::TerrainGrid& grid);

		HotTileSet(const HotTileSet&) = delete;
		HotTileSet& operator=(const HotTileSet&) = delete;

		const TerrainImpl::TerrainGrid& GetGrid() const { return _grid; }
		u32 GetSide() const { return TerrainImpl::TileSamples(_grid.tilePages); }

		void SetLimit(u32 dirtyTiles) { _limit = dirtyTiles; }
		u32 GetLimit() const { return _limit; }

		bool Heat(i32 x, i32 z, const Path& physicalPath, const Guid& asset, const DecodedTile* decoded, str& outError);
		HotTile* Find(i32 x, i32 z);
		bool IsHot(i32 x, i32 z) const;
		bool FindAsset(const Guid& asset, i32& outX, i32& outZ) const;

		// exclusive while samples change, shared while read
		std::shared_mutex& GetMutex() const { return _mutex; }
		// GetMutex locked by caller
		const DecodedTile* FindDataLocked(i32 x, i32 z) const;

		// tile-local samples changed, under exclusive lock
		void MarkHeights(HotTile& tile, i32 firstX, i32 firstZ, i32 lastX, i32 lastZ);
		// exact patches in place of MarkHeights' rough ones, under exclusive lock
		void RefinePatches();
		// a plane other than heights changed, under exclusive lock
		void MarkDirty(HotTile& tile);

		void NoteEdit(const TerrainImpl::PageEdit& edit);
		u64 GetEditSerial() const { return _editSerial.load(std::memory_order_acquire); }
		u64 GetFinalSerial() const { return _finalSerial.load(std::memory_order_acquire); }
		bool ListEdits(u64 since, Vector<TerrainImpl::PageEdit>& out) const;

		bool Save(HotTile& tile, str& outError);
		void Cool();
		void Discard(i32 x, i32 z);
		void DiscardAll();
		// tile files rewritten outside hot tiles
		void NoteFilesChanged();
		u64 GetCoolSerial() const { return _coolSerial.load(std::memory_order_acquire); }

		u32 GetHotCount() const;
		u32 GetDirtyCount() const;
		void ListHot(Vector<TerrainImpl::TileCoord>& out) const;
		void TakeHeated(Vector<Guid>& out);
		bool HashTile(i32 x, i32 z, u64& outKey) const;
	private:
		TerrainImpl::TerrainGrid _grid;
		mutable std::shared_mutex _mutex;
		Vector<std::unique_ptr<HotTile>> _tiles{GetMemoryResource(MemTag::Editor)};
		Vector<Guid> _heated{GetMemoryResource(MemTag::Editor)};
		u32 _limit = 0;
		mutable std::mutex _editMutex;
		Vector<std::pair<u64, TerrainImpl::PageEdit>> _edits{GetMemoryResource(MemTag::Editor)};
		std::atomic<u64> _editSerial{0};
		std::atomic<u64> _finalSerial{0};
		std::atomic<u64> _coolSerial{0};
	};

	SHALLTEAR_TERRAINTOOLS_API std::shared_ptr<HotTileSet> HotTilesFor(const Guid& terrain, const TerrainImpl::TerrainGrid& grid);
	SHALLTEAR_TERRAINTOOLS_API std::shared_ptr<HotTileSet> FindHotTiles(const Guid& terrain);
	SHALLTEAR_TERRAINTOOLS_API std::shared_ptr<HotTileSet> FindHotTileSet(const Guid& tileAsset, i32& outX, i32& outZ);
	SHALLTEAR_TERRAINTOOLS_API void ForEachHotTileSet(void (*visit)(HotTileSet& hot, void* user), void* user);
	SHALLTEAR_TERRAINTOOLS_API u32 CountDirtyHotTiles();
	SHALLTEAR_TERRAINTOOLS_API void ForgetHotTiles(const Guid& terrain);
	SHALLTEAR_TERRAINTOOLS_API void ForgetAllHotTiles();

} // namespace Shalltear::TerrainTools
