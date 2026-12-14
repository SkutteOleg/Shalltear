#pragma once

#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainLayer.h"

namespace Shalltear::TerrainCSharpImpl {

	inline TerrainLayer* SampleLayerAt(const Terrain& terrain, const Vec3& worldPosition) {
		Handle<TerrainLayer> layer;
		return terrain.SampleLayer(worldPosition, layer) ? layer.Get() : nullptr;
	}

} // namespace Shalltear::TerrainCSharpImpl
