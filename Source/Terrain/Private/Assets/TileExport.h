#pragma once

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {
	class TerrainTileAsset;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	using TileExportHook = bool (*)(const TerrainTileAsset& tile, const Path& physicalPath);

	void SetTileExportHook(TileExportHook hook, const void* owner);
	u32 ClearTileExportHookOwnedBy(const void* owner);

} // namespace Shalltear::TerrainImpl
