#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Edit/HotTiles.h"
#include "FarCache/FarCache.h"
#include "Pages/PageSource.h"
#include "Sources/TileReader.h"
#include "TerrainToolsAPI.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <span>

namespace Shalltear::TerrainTools {

	inline constexpr u32 DECODED_TILES = 16;

	class SHALLTEAR_TERRAINTOOLS_API EditorSource final : public TerrainImpl::IPageSource {
	public:
		// farCache empty -> no page past tiles' top level
		EditorSource(const TerrainImpl::TerrainGrid& grid, std::span<const TileFile> tiles, const Path& farCache, std::shared_ptr<HotTileSet> hot = {});
		~EditorSource() override;

		EditorSource(const EditorSource&) = delete;
		EditorSource& operator=(const EditorSource&) = delete;

		const TerrainImpl::TerrainGrid& GetGrid() const override { return _reader.GetGrid(); }
		std::span<const TerrainImpl::TileCoord> GetTiles() const override { return _reader.GetCoords(); }
		bool Read(TerrainImpl::PageKey key, TerrainImpl::PageData& out) override;
		bool ReadDetails(TerrainImpl::PageKey key, Vector<TerrainImpl::PageDetailPlane>& out) override;
		bool ReadTrees(TerrainImpl::PageKey key, Vector<TerrainImpl::PageTree>& out) override;
		u64 GetRevision(TerrainImpl::PageKey key) const override;
		bool IsReady() const override;
		void Update() override;
		bool IsEditable() const override { return _hot != nullptr; }
		u64 GetEditSerial() const override { return _hot ? _hot->GetEditSerial() : 0; }
		bool ListEdits(u64 since, Vector<TerrainImpl::PageEdit>& out) const override;
		bool Patch(TerrainImpl::PageKey key, const TerrainImpl::PageEdit& edit, TerrainImpl::PageData& page, TerrainImpl::PagePatch& out) override;

		TileReader& GetReader() { return _reader; }
		const std::shared_ptr<HotTileSet>& GetHotTiles() const { return _hot; }
		FarCache* GetFarCache() { return _far.get(); }
		f32 GetFarProgress() const { return _farProgress.load(std::memory_order_relaxed); }
		bool IsFarCacheBuilding() const { return _farBuilding.load(std::memory_order_acquire); }
		bool IsFarCacheUpdating() const;
		u32 GetTileLevels() const { return _tileLevels; }
		void RefreshFarPages();

		static void ForEachLive(void (*visit)(EditorSource& source, void* user), void* user);
	private:
		void RunFarCache();
		void Report(TerrainImpl::PageKey key, const str& error);

		std::shared_ptr<HotTileSet> _hot;
		TileReader _reader;
		std::unique_ptr<FarCache> _far;
		u32 _tileLevels = 1;
		JobHandle _farJob;
		std::atomic<f32> _farProgress{0.0f};
		std::atomic<bool> _farBuilding{false};
		std::atomic<bool> _cancel{false};
		mutable std::mutex _farMutex;
		bool _farRunning = false;
		bool _farAgain = false;
		u64 _seenFinal = 0;
		std::mutex _reportMutex;
		Vector<u64> _reported{GetMemoryResource(MemTag::Editor)};
	};

} // namespace Shalltear::TerrainTools
