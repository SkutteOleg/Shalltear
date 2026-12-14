#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "Pages/PageSource.h"
#include "Sources/TileReader.h"
#include "TerrainToolsAPI.h"

#include <atomic>
#include <shared_mutex>

namespace Shalltear::TerrainTools {

	inline constexpr u16 FAR_CACHE_VERSION = 2;

	struct FarCacheStats {
		u32 pages = 0;
		u32 built = 0;
		u32 tilesHashed = 0;
		u32 tilesDerived = 0;
		u32 lanes = 0;
	};

	// mip 0 of a page's textures
	struct PageTexels {
		Grid<u8> normals;
		Grid<u8> weights;
		Grid<u8> wide;
	};

	class SHALLTEAR_TERRAINTOOLS_API FarCache {
	public:
		// reader must outlive the cache
		FarCache(TileReader& reader, const Path& file);

		FarCache(const FarCache&) = delete;
		FarCache& operator=(const FarCache&) = delete;

		// progress 0 to 1, file left unchanged on cancel
		bool Update(std::atomic<f32>* progress = nullptr, const std::atomic<bool>* cancel = nullptr);

		bool Read(TerrainImpl::PageKey key, TerrainImpl::PageData& out) const;
		bool ReadTexels(TerrainImpl::PageKey key, PageTexels& out) const;

		u32 GetTopLevel() const { return _topLevel; }
		u64 GetGeneration() const { return _generation.load(std::memory_order_acquire); }
		bool IsBuilt() const { return GetGeneration() > 0; }
		const FarCacheStats& GetStats() const { return _stats; }
		const Path& GetFile() const { return _file; }
		bool HasPage(TerrainImpl::PageKey key) const;
		u64 GetInputKey(TerrainImpl::PageKey key) const;
	private:
		struct Entry {
			TerrainImpl::PageKey key;
			u64 inputKey = 0;
			u64 offset = 0;
			u32 size = 0;
		};

		struct Stamp {
			i32 x = 0;
			i32 z = 0;
			u64 size = 0;
			u64 writeTime = 0;
			u64 fileKey = 0;
		};

		struct Record;

		bool LoadDirectory(Vector<Entry>& entries, Vector<Stamp>& stamps) const;
		const Entry* FindEntry(TerrainImpl::PageKey key) const;
		bool ReadRecord(const Path& file, const Entry& entry, Record& out) const;

		TileReader& _reader;
		Path _file;
		u32 _tileLevels = 1;
		u32 _topLevel = 0;
		Vector<TerrainImpl::PageKey> _pages{GetMemoryResource(MemTag::Editor)};
		mutable std::shared_mutex _mutex;
		Vector<Entry> _entries{GetMemoryResource(MemTag::Editor)};
		std::atomic<u64> _generation{0};
		FarCacheStats _stats;
	};

	SHALLTEAR_TERRAINTOOLS_API bool DeriveTilePage(TileReader& reader, TerrainImpl::PageKey key, TerrainImpl::PageData& out, PageTexels& outTexels,
												   str& outError);

} // namespace Shalltear::TerrainTools
