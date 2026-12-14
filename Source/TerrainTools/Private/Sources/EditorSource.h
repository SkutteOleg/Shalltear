#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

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
		EditorSource(const TerrainImpl::TerrainGrid& grid, std::span<const TileFile> tiles, const Path& farCache);
		~EditorSource() override;

		EditorSource(const EditorSource&) = delete;
		EditorSource& operator=(const EditorSource&) = delete;

		const TerrainImpl::TerrainGrid& GetGrid() const override { return _reader.GetGrid(); }
		std::span<const TerrainImpl::TileCoord> GetTiles() const override { return _reader.GetCoords(); }
		bool Read(TerrainImpl::PageKey key, TerrainImpl::PageData& out) override;
		u64 GetRevision(TerrainImpl::PageKey key) const override;
		bool IsReady() const override;

		TileReader& GetReader() { return _reader; }
		FarCache* GetFarCache() { return _far.get(); }
		f32 GetFarProgress() const { return _farProgress.load(std::memory_order_relaxed); }
		bool IsFarCacheBuilding() const { return _farBuilding.load(std::memory_order_acquire); }
		u32 GetTileLevels() const { return _tileLevels; }

		static void ForEachLive(void (*visit)(EditorSource& source, void* user), void* user);
	private:
		void BuildFarCache();
		void Report(TerrainImpl::PageKey key, const str& error);

		TileReader _reader;
		std::unique_ptr<FarCache> _far;
		u32 _tileLevels = 1;
		JobHandle _farJob;
		std::atomic<f32> _farProgress{0.0f};
		std::atomic<bool> _farBuilding{false};
		std::atomic<bool> _cancel{false};
		std::mutex _reportMutex;
		Vector<u64> _reported{GetMemoryResource(MemTag::Editor)};
	};

} // namespace Shalltear::TerrainTools
