#pragma once

#include "Shalltear/Core/Types.h"

#include "Pages/PageSource.h"

#include <span>

namespace Shalltear::UI {
	class Context;
} // namespace Shalltear::UI

namespace Shalltear::TerrainEditor {

	void OpenImportHeights(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> selection);
	void OpenExportHeights(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> selection);
	void OpenImportWeights(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> selection);
	void OpenExportWeights(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> selection);
	void OpenChangeGrid(UI::Context& context, u64 terrain);

} // namespace Shalltear::TerrainEditor
