#pragma once

#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/Terrain.h"

#include "Store/PageStore.h"

namespace Shalltear::TerrainImpl {

	// terrain-local, finest resident level over the point
	bool SampleAt(const PageStore& store, const Vec3& local, TerrainSample& out);
	// terrain-local, finest resident level along the ray
	bool RaycastPages(const PageStore& store, const Ray& local, f32 maxDistance, TerrainHit& out);

} // namespace Shalltear::TerrainImpl
