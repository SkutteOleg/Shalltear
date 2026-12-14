#pragma once

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/StringHash.h"

#include "Shalltear/Terrain/Terrain.h"

namespace Shalltear {

	struct TerrainRegionEvent {
		Handle<Terrain> terrain;
		// level 0 page's box
		AABB bounds;
	};

	namespace TerrainEvents {
		inline constexpr Event<TerrainRegionEvent> RegionLoaded{"Terrain.RegionLoaded"_hash};
		inline constexpr Event<TerrainRegionEvent> RegionUnloaded{"Terrain.RegionUnloaded"_hash};
		inline constexpr Event<TerrainRegionEvent> RegionChanged{"Terrain.RegionChanged"_hash};
		inline constexpr Event<TerrainRegionEvent> TreeCellLoaded{"Terrain.TreeCellLoaded"_hash};
	} // namespace TerrainEvents

} // namespace Shalltear
