#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAsset.h"

#include <span>

namespace Shalltear {
	class Terrain;
	namespace UI {
		class Context;
	} // namespace UI
	namespace TerrainImpl {
		struct TileCoord;
	} // namespace TerrainImpl
} // namespace Shalltear

namespace Shalltear::TerrainEditor {

	str TreeName(const TerrainTreeKind& kind);

	bool AddTree(Terrain& terrain, const Guid& prefab);
	bool SetTreePrefab(Terrain& terrain, u32 index, const Guid& prefab);
	// tile trees cleared as a task, terrain's undo history dropped
	bool RemoveTree(Terrain& terrain, u32 index);
	bool MassPlaceTrees(Terrain& terrain, std::span<const TerrainImpl::TileCoord> tiles, u32 count, bool keepExisting);

	void OpenAddTreeMenu(UI::Context& context, Vec2 anchorPx, u64 terrain);
	void AskRemoveTree(UI::Context& context, u64 terrain, u32 index);
	void OpenMassPlace(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> tiles);

} // namespace Shalltear::TerrainEditor
