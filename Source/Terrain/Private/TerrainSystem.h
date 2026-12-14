#pragma once

#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {
	class Terrain;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	void RegisterStage(const void* owner);
	void ReleaseTerrainList();

	void AddTerrain(Terrain* terrain);
	void RemoveTerrain(Terrain* terrain);
	std::span<Terrain* const> GetEnabledTerrains();

	u64 GetStageVisits();

} // namespace Shalltear::TerrainImpl
