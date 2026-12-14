#include "Assets/TileExport.h"

#include "Shalltear/Terrain/TerrainTileAsset.h"

#include <atomic>

namespace Shalltear::TerrainImpl {

	namespace {

		std::atomic<TileExportHook> _hook{nullptr};
		std::atomic<const void*> _owner{nullptr};

	} // anonymous namespace

	void SetTileExportHook(TileExportHook hook, const void* owner) {
		_owner.store(owner, std::memory_order_release);
		_hook.store(hook, std::memory_order_release);
	}

	u32 ClearTileExportHookOwnedBy(const void* owner) {
		if (!_hook.load(std::memory_order_acquire) || _owner.load(std::memory_order_acquire) != owner) {
			return 0;
		}
		_hook.store(nullptr, std::memory_order_release);
		_owner.store(nullptr, std::memory_order_release);
		return 1;
	}

} // namespace Shalltear::TerrainImpl

namespace Shalltear {

	bool TerrainTileAsset::Export(const Path& destPath) const {
		const TerrainImpl::TileExportHook hook = TerrainImpl::_hook.load(std::memory_order_acquire);
		return !hook || hook(*this, destPath);
	}

} // namespace Shalltear
