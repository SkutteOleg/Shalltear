#pragma once

#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

namespace Shalltear::TerrainPhysics3DImpl {

	void AddCollider(TerrainCollider* collider);
	void RemoveCollider(TerrainCollider* collider);
	void UpdateColliders();
	void ReleaseColliders();

	struct ColliderAccess {
		static void Update(TerrainCollider& collider) { collider.Update(); }
	};

} // namespace Shalltear::TerrainPhysics3DImpl
