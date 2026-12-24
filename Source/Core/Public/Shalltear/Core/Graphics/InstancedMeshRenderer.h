#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/MathReflect.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Quat.h"
#include "Shalltear/Core/Scene/Component.h"

#include <span>

namespace Shalltear {

	class SceneObject;
	class InstancedMeshRenderer;

	namespace GraphicsInternal {
		struct InstanceBatchAccess;
	}

	struct MeshInstance {
		Vec3 position{};
		Quat rotation = Quat::Identity();
		Vec3 scale{1.0f, 1.0f, 1.0f};
		Color color = Color::White();

		SLT_REFLECT_VALUE(MeshInstance)
		SLT_REFLECT_FIELD(position)
		SLT_REFLECT_FIELD(rotation)
		SLT_REFLECT_FIELD(scale)
		SLT_REFLECT_FIELD(color)
		SLT_END_REFLECT()

		Mat4 ToMatrix() const { return Mat4::TRS(position, rotation, scale); }
	};

	// never saved with a scene
	class SHALLTEAR_CORE_API InstanceBatch {
	public:
		InstanceBatch();
		~InstanceBatch();
		InstanceBatch(const InstanceBatch&) = delete;
		InstanceBatch& operator=(const InstanceBatch&) = delete;

		// placed by owner's world matrix, picked/outlined as owner
		void SetOwner(Handle<SceneObject> owner);
		Handle<SceneObject> GetOwner() const { return _owner; }

		void SetMesh(Handle<MeshAsset> mesh);
		Handle<MeshAsset> GetMesh() const { return _mesh; }

		// mesh's placement inside each instance
		void SetMeshMatrix(const Mat4& matrix);
		const Mat4& GetMeshMatrix() const { return _meshMatrix; }

		u32 GetMaterialCount() const { return static_cast<u32>(_materials.size()); }
		Handle<MaterialAsset> GetMaterial(u32 slot) const {
			return slot < _materials.size() ? _materials[slot] : Handle<MaterialAsset>{};
		}
		void SetMaterial(u32 slot, Handle<MaterialAsset> material);
		void SetMaterials(std::span<const Handle<MaterialAsset>> materials);

		ShadowCasting GetCastShadows() const { return _castShadows; }
		void SetCastShadows(ShadowCasting casting) { _castShadows = casting; }
		bool GetReceiveShadows() const { return _receiveShadows; }
		void SetReceiveShadows(bool receive) { _receiveShadows = receive; }
		u32 GetRenderingLayerMask() const { return _renderingLayerMask; }
		void SetRenderingLayerMask(u32 mask) { _renderingLayerMask = mask; }

		u32 GetInstanceCount() const { return static_cast<u32>(_instances.size()); }
		MeshInstance GetInstance(u32 index) const { return index < _instances.size() ? _instances[index] : MeshInstance{}; }
		std::span<const MeshInstance> GetInstances() const { return _instances; }
		void SetInstances(std::span<const MeshInstance> instances);
		// false for a range past end (nothing changed)
		bool SetInstanceRange(u32 first, std::span<const MeshInstance> instances);
		void ResizeInstances(u32 count);

		// owner-local, all instances' mesh bounds
		AABB GetBounds() const;

		void SetDrawn(bool drawn);
		bool IsDrawn() const { return _drawn; }

		// dithered share hidden out of 255, above for level fading in
		void SetLODFade(u8 fade, bool above) {
			_lodFade = fade;
			_lodFadeAbove = above;
		}
		u8 GetLODFade() const { return _lodFade; }
		bool IsLODFadeAbove() const { return _lodFadeAbove; }

		struct Cache;
	private:
		friend class InstancedMeshRenderer;
		friend struct GraphicsInternal::InstanceBatchAccess;

		void Changed();
		void Register();
		void Unregister();

		Handle<SceneObject> _owner;
		Handle<MeshAsset> _mesh;
		Mat4 _meshMatrix = Mat4::Identity();
		Vector<Handle<MaterialAsset>> _materials{GetMemoryResource(MemTag::Scene)};
		Vector<MeshInstance> _instances{GetMemoryResource(MemTag::Scene)};
		Cache* _cache = nullptr;
		u64 _renderer = 0;
		u32 _renderingLayerMask = 1;
		ShadowCasting _castShadows = ShadowCasting::On;
		bool _receiveShadows = true;
		u8 _lodFade = 0;
		bool _lodFadeAbove = false;
		bool _drawn = false;
		bool _registered = false;
	};

	class SHALLTEAR_CORE_API InstancedMeshRenderer : public Component {
	public:
		SLT_REFLECT_COMPONENT(InstancedMeshRenderer, Component)
		SLT_REFLECT_FIELD(_mesh)
		SLT_REFLECT_ARRAY(_materials, SLT_HIDDEN)
		SLT_REFLECT_FIELD(_castShadows)
		SLT_REFLECT_FIELD(_receiveShadows)
		SLT_REFLECT_FIELD(_renderingLayerMask)
		SLT_REFLECT_ARRAY(_instances)
		SLT_END_REFLECT()

		InstancedMeshRenderer();
		~InstancedMeshRenderer() override;

		Handle<MeshAsset> GetMesh() const { return _mesh; }
		void SetMesh(Handle<MeshAsset> mesh) { _mesh = mesh; }

		u32 GetMaterialCount() const { return static_cast<u32>(_materials.size()); }
		Handle<MaterialAsset> GetMaterial(u32 slot) const {
			return slot < _materials.size() ? _materials[slot] : Handle<MaterialAsset>{};
		}
		void SetMaterial(u32 slot, Handle<MaterialAsset> material);

		ShadowCasting GetCastShadows() const { return _castShadows; }
		void SetCastShadows(ShadowCasting casting) { _castShadows = casting; }
		bool GetReceiveShadows() const { return _receiveShadows; }
		void SetReceiveShadows(bool receive) { _receiveShadows = receive; }
		u32 GetRenderingLayerMask() const { return _renderingLayerMask; }
		void SetRenderingLayerMask(u32 mask) { _renderingLayerMask = mask; }

		u32 GetInstanceCount() const { return static_cast<u32>(_instances.size()); }
		MeshInstance GetInstance(u32 index) const { return index < _instances.size() ? _instances[index] : MeshInstance{}; }
		std::span<const MeshInstance> GetInstances() const { return _instances; }
		bool SetInstance(u32 index, const MeshInstance& instance);
		void AddInstance(const MeshInstance& instance) { _instances.push_back(instance); }
		bool RemoveInstance(u32 index);
		void SetInstances(std::span<const MeshInstance> instances) { _instances.assign(instances.begin(), instances.end()); }
		bool SetInstanceRange(u32 first, std::span<const MeshInstance> instances);
		void ClearInstances() { _instances.clear(); }

		// owner-local, all instances' mesh bounds
		AABB GetBounds() const;
	protected:
		void OnEnable() override;
		void OnDisable() override;
	private:
		friend struct GraphicsInternal::InstanceBatchAccess;

		void Sync();

		Handle<MeshAsset> _mesh;
		Vector<Handle<MaterialAsset>> _materials{GetMemoryResource(MemTag::Scene)};
		Vector<MeshInstance> _instances{GetMemoryResource(MemTag::Scene)};
		u32 _renderingLayerMask = 1;
		ShadowCasting _castShadows = ShadowCasting::On;
		bool _receiveShadows = true;

		InstanceBatch _batch;
		u64 _synced = 0;
	};

} // namespace Shalltear
