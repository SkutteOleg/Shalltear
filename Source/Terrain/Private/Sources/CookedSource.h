#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Assets/CookedAssets.h"
#include "Pages/PageSource.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <span>

namespace Shalltear {
	class TerrainAsset;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	class CookedSource final : public IPageSource {
	public:
		CookedSource(const TerrainAsset& asset, std::shared_ptr<const CookedTerrain> cooked);

		const TerrainGrid& GetGrid() const override { return _grid; }
		std::span<const TileCoord> GetTiles() const override { return _coords; }
		bool Read(PageKey key, PageData& out) override;
		bool ReadDetails(PageKey key, Vector<PageDetailPlane>& out) override;
		bool ReadTrees(PageKey key, Vector<PageTree>& out) override;
		void Prepare(PageKey key) override;
		void WantTextures(bool wanted) override { _textures.store(wanted, std::memory_order_release); }
		PageFormats GetTextureFormats() const override { return _cooked->formats; }

		u32 GetLoadedTileCount();
	private:
		struct Tile {
			Guid guid;
			std::shared_ptr<const CookedTile> cooked;
			bool failed = false;
		};

		bool FindTile(PageKey key, size_t& outIndex, TileCoord& outPlace) const;
		std::shared_ptr<const CookedTile> TileAt(size_t index);
		bool ReadRange(const CookedPayload& payload, u64 offset, u32 size, PageKey key, bool headOnly, PageData& out) const;

		TerrainGrid _grid;
		u32 _tileLevels = 1;
		std::shared_ptr<const CookedTerrain> _cooked;
		Vector<TileCoord> _coords{GetMemoryResource(MemTag::Scene)};
		Vector<Tile> _tiles{GetMemoryResource(MemTag::Scene)};
		std::mutex _mutex;
		std::atomic<bool> _textures{true};
	};

} // namespace Shalltear::TerrainImpl
