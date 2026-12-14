#pragma once

#include "Shalltear/Terrain/TerrainEvents.h"
#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

namespace Shalltear::TerrainPhysics3DImpl {

	void AddCollider(TerrainCollider* collider);
	void RemoveCollider(TerrainCollider* collider);
	void UpdateColliders();
	void RefreshChangedPage(const TerrainRegionEvent& event);
	void ReleaseColliders();

	struct ColliderAccess {
		static void Update(TerrainCollider& collider) { collider.Update(); }
		static Terrain* FindTerrain(const TerrainCollider& collider) { return collider.FindTerrain(); }
	};

} // namespace Shalltear::TerrainPhysics3DImpl
