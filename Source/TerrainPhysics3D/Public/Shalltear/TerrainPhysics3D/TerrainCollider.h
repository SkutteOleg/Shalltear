#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Physics3D/HeightFieldCollider.h"
#include "Shalltear/Physics3D/PhysicsMaterial.h"
#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "Shalltear/TerrainPhysics3D/TerrainPhysics3DAPI.h"

#include <span>

namespace Shalltear {

	namespace TerrainPhysics3DImpl {
		struct ColliderAccess;
	} // namespace TerrainPhysics3DImpl

	enum class TerrainCollisionMode : u8 {
		AroundViewers = 0,
		Everything = 1,
	};

} // namespace Shalltear

SLT_REFLECT_ENUM(::Shalltear::TerrainCollisionMode)
SLT_ENUM_VALUE(AroundViewers)
SLT_ENUM_VALUE(Everything)
SLT_END_ENUM()

namespace Shalltear {

	class SHALLTEAR_TERRAINPHYSICS3D_API TerrainCollider : public HeightFieldCollider {
	public:
		SLT_REFLECT_COMPONENT(TerrainCollider, HeightFieldCollider)
		SLT_REFLECT_ARRAY(_layerMaterials)
		SLT_REFLECT_FIELD(_mode)
		SLT_REFLECT_FIELD(_collisionDistance, SLT_RANGE(16.0f, 4096.0f))
		SLT_REFLECT_FIELD(_treeColliders)
		SLT_END_REFLECT()

		TerrainCollider() = default;
		~TerrainCollider() override;

		// per place in terrain asset's layers, Material where unset
		const Vector<Handle<PhysicsMaterial>>& GetLayerMaterials() const { return _layerMaterials; }
		void SetLayerMaterials(std::span<const Handle<PhysicsMaterial>> materials);
		TerrainCollisionMode GetMode() const { return _mode; }
		void SetMode(TerrainCollisionMode mode);
		f32 GetCollisionDistance() const { return _collisionDistance; }
		void SetCollisionDistance(f32 meters);
		bool GetTreeColliders() const { return _treeColliders; }
		void SetTreeColliders(bool on) { _treeColliders = on; }
		u32 GetTreeColliderCount() const { return static_cast<u32>(_treeShapes.size()); }

		bool IsLoadedAt(const Vec3& worldPosition) const;
		void RefreshPages(std::span<const TerrainPageCoord> pages);
		void RefreshAll();
	protected:
		void OnEnable() override;
		void OnDisable() override;
	private:
		friend struct TerrainPhysics3DImpl::ColliderAccess;

		struct PageField {
			TerrainPageCoord page;
			u32 field = 0;
			u64 seen = 0;
		};

		void Update();
		Terrain* FindTerrain() const;
		PageField* FindPage(TerrainPageCoord page);
		const PageField* FindPage(TerrainPageCoord page) const;
		void AddPage(const TerrainAsset& asset, TerrainPageCoord page);
		void ReadEverything(Terrain& terrain, const TerrainAsset& asset);
		void DropFields();
		void UpdateTrees(Terrain& terrain, const TerrainAsset& asset);
		void DropTrees();

		Vector<Handle<PhysicsMaterial>> _layerMaterials{GetMemoryResource(MemTag::Physics)};
		TerrainCollisionMode _mode = TerrainCollisionMode::AroundViewers;
		f32 _collisionDistance = 256.0f;
		bool _treeColliders = true;

		Vector<PageField> _pages{GetMemoryResource(MemTag::Physics)};
		const TerrainAsset* _builtAsset = nullptr;
		TerrainCollisionMode _builtMode = TerrainCollisionMode::AroundViewers;
		u64 _ticks = 0;
		bool _complete = false;
		bool _warned = false;
		bool _pagesMoved = false;
		bool _allTrees = false;
		Vector<Guid> _treePrefabs{GetMemoryResource(MemTag::Physics)};
		Vector<Handle<SceneObject>> _treePrototypes{GetMemoryResource(MemTag::Physics)};
		// per tree id: shapes + last pass seen
		HashMap<u64, std::pair<u32, u64>> _treeShapes{GetMemoryResource(MemTag::Physics)};
		Vector<TerrainTree> _found{GetMemoryResource(MemTag::Physics)};
		Vector<TerrainTree> _near{GetMemoryResource(MemTag::Physics)};
		u64 _treeRevision = 0;
		u64 _treePass = 0;
	};

} // namespace Shalltear
