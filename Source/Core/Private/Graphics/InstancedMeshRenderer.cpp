#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"

#include "Shalltear/Core/Math/HalfFloat.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Graphics/InstanceBatchCache.h"

#include <algorithm>
#include <bit>

namespace Shalltear {

	namespace {

		AABB BoundsOf(const MeshAsset* mesh, std::span<const MeshInstance> instances, const Mat4& meshMatrix) {
			AABB bounds = AABB::Empty();
			if (!mesh || !mesh->bounds.IsValid()) {
				return bounds;
			}
			for (const MeshInstance& instance : instances) {
				bounds.Encapsulate(mesh->bounds.Transformed(instance.ToMatrix() * meshMatrix));
			}
			return bounds;
		}

		f32 TintBits(f32 low, f32 high) {
			const u32 packed = static_cast<u32>(Math::FloatToHalf(1.0f - low)) | (static_cast<u32>(Math::FloatToHalf(1.0f - high)) << 16);
			return std::bit_cast<f32>(packed);
		}

		void FillRecord(InstanceRecord& record, const Mat4& world, const Color& tint) {
			record.world = world;
			Mat3 normalMatrix;
			if (!world.ToMat3().TryInvert(normalMatrix)) {
				normalMatrix = Mat3::Identity();
			}
			normalMatrix = normalMatrix.Transposed();
			record.normalMatrix0 = Vec4(normalMatrix.GetColumn(0), TintBits(tint.r, tint.g));
			record.normalMatrix1 = Vec4(normalMatrix.GetColumn(1), TintBits(tint.b, tint.a));
			record.normalMatrix2 = Vec4(normalMatrix.GetColumn(2), 0.0f);
		}

		bool SameBounds(const AABB& a, const AABB& b) {
			return a.min == b.min && a.max == b.max;
		}

		u64 _lastRevision = 0;

		u64 HashInstances(std::span<const MeshInstance> instances) {
			u64 hash = 0xcbf29ce484222325ull ^ instances.size();
			auto mix = [&hash](f32 value) {
				hash = (hash ^ std::bit_cast<u32>(value)) * 0x100000001b3ull;
			};
			for (const MeshInstance& instance : instances) {
				mix(instance.position.x);
				mix(instance.position.y);
				mix(instance.position.z);
				mix(instance.rotation.x);
				mix(instance.rotation.y);
				mix(instance.rotation.z);
				mix(instance.rotation.w);
				mix(instance.scale.x);
				mix(instance.scale.y);
				mix(instance.scale.z);
				mix(instance.color.r);
				mix(instance.color.g);
				mix(instance.color.b);
				mix(instance.color.a);
			}
			return hash | 1u;
		}

	} // anonymous namespace

	InstanceBatch::InstanceBatch() : _cache(New<Cache>(MemTag::Graphics)) {}

	InstanceBatch::~InstanceBatch() {
		Unregister();
		Delete(_cache);
	}

	void InstanceBatch::SetOwner(Handle<SceneObject> owner) {
		if (owner == _owner) {
			return;
		}
		Unregister();
		_owner = owner;
		_cache->recordsValid = false;
		Register();
	}

	void InstanceBatch::SetMeshMatrix(const Mat4& matrix) {
		_meshMatrix = matrix;
		Changed();
	}

	void InstanceBatch::SetMesh(Handle<MeshAsset> mesh) {
		_mesh = mesh;
		_cache->boundsValid = false;
	}

	void InstanceBatch::SetMaterial(u32 slot, Handle<MaterialAsset> material) {
		if (slot >= _materials.size()) {
			_materials.resize(slot + 1);
		}
		_materials[slot] = material;
	}

	void InstanceBatch::SetMaterials(std::span<const Handle<MaterialAsset>> materials) {
		_materials.assign(materials.begin(), materials.end());
	}

	void InstanceBatch::SetInstances(std::span<const MeshInstance> instances) {
		_instances.assign(instances.begin(), instances.end());
		Changed();
	}

	bool InstanceBatch::SetInstanceRange(u32 first, std::span<const MeshInstance> instances) {
		if (first > _instances.size() || instances.size() > _instances.size() - first) {
			return false;
		}
		std::copy(instances.begin(), instances.end(), _instances.begin() + first);
		Changed();
		return true;
	}

	void InstanceBatch::ResizeInstances(u32 count) {
		_instances.resize(count);
		Changed();
	}

	AABB InstanceBatch::GetBounds() const {
		const MeshAsset* mesh = _mesh.Get();
		if (!_cache->boundsValid || _cache->boundsMesh != mesh || !mesh || !SameBounds(_cache->meshBounds, mesh->bounds)) {
			_cache->localBounds = BoundsOf(mesh, _instances, _meshMatrix);
			_cache->boundsMesh = mesh;
			_cache->meshBounds = mesh ? mesh->bounds : AABB::Empty();
			_cache->boundsValid = true;
		}
		return _cache->localBounds;
	}

	void InstanceBatch::SetDrawn(bool drawn) {
		_drawn = drawn;
		if (drawn) {
			Register();
		} else {
			Unregister();
		}
	}

	void InstanceBatch::Changed() {
		_cache->recordsValid = false;
		_cache->boundsValid = false;
	}

	void InstanceBatch::Register() {
		if (_drawn && !_registered) {
			_registered = GraphicsInternal::RegisterInstanceBatch(*this);
		}
	}

	void InstanceBatch::Unregister() {
		if (_registered) {
			GraphicsInternal::UnregisterInstanceBatch(*this);
			_registered = false;
		}
	}

	void GraphicsInternal::InstanceBatchAccess::Prepare(InstanceBatch& batch) {
		InstanceBatch::Cache& cache = *batch._cache;
		const SceneObject* owner = batch._owner.Get();
		if (!owner || !batch._mesh.Get()) {
			cache.recordsValid = false;
			return;
		}
		batch.GetBounds();
		const Mat4& world = owner->GetWorldMatrix();
		if (cache.recordsValid && cache.ownerWorld == world) {
			return;
		}
		const u32 count = static_cast<u32>(batch._instances.size());
		cache.records.resize(count);
		u32 front = 0;
		u32 mirrored = count;
		for (const MeshInstance& instance : batch._instances) {
			const Mat4 placed = world * instance.ToMatrix() * batch._meshMatrix;
			InstanceRecord& record = placed.ToMat3().Determinant() < 0.0f ? cache.records[--mirrored] : cache.records[front++];
			FillRecord(record, placed, instance.color);
		}
		cache.mirroredFirst = front;
		cache.revision = ++_lastRevision;
		cache.ownerWorld = world;
		cache.recordsValid = true;
	}

	InstancedMeshRenderer::InstancedMeshRenderer() = default;

	InstancedMeshRenderer::~InstancedMeshRenderer() = default;

	void InstancedMeshRenderer::SetMaterial(u32 slot, Handle<MaterialAsset> material) {
		if (slot >= _materials.size()) {
			_materials.resize(slot + 1);
		}
		_materials[slot] = material;
	}

	bool InstancedMeshRenderer::SetInstance(u32 index, const MeshInstance& instance) {
		if (index >= _instances.size()) {
			return false;
		}
		_instances[index] = instance;
		return true;
	}

	bool InstancedMeshRenderer::RemoveInstance(u32 index) {
		if (index >= _instances.size()) {
			return false;
		}
		_instances.erase(_instances.begin() + index);
		return true;
	}

	bool InstancedMeshRenderer::SetInstanceRange(u32 first, std::span<const MeshInstance> instances) {
		if (first > _instances.size() || instances.size() > _instances.size() - first) {
			return false;
		}
		std::copy(instances.begin(), instances.end(), _instances.begin() + first);
		return true;
	}

	AABB InstancedMeshRenderer::GetBounds() const {
		return BoundsOf(_mesh.Get(), _instances, Mat4::Identity());
	}

	void InstancedMeshRenderer::OnEnable() {
		_batch._renderer = GetInstanceId();
		_synced = 0;
		Sync();
		_batch.SetOwner(GetOwner());
		_batch.SetDrawn(true);
		GraphicsInternal::RegisterInstancedRenderer(Handle<InstancedMeshRenderer>(this));
	}

	void InstancedMeshRenderer::OnDisable() {
		GraphicsInternal::UnregisterInstancedRenderer(Handle<InstancedMeshRenderer>(this));
		_batch.SetDrawn(false);
	}

	void InstancedMeshRenderer::Sync() {
		if (_batch._mesh != _mesh) {
			_batch.SetMesh(_mesh);
		}
		if (!std::equal(_materials.begin(), _materials.end(), _batch._materials.begin(), _batch._materials.end())) {
			_batch.SetMaterials(_materials);
		}
		_batch._castShadows = _castShadows;
		_batch._receiveShadows = _receiveShadows;
		_batch._renderingLayerMask = _renderingLayerMask;
		_batch.SetOwner(GetOwner());
		const u64 hash = HashInstances(_instances);
		if (hash != _synced) {
			_batch.SetInstances(_instances);
			_synced = hash;
		}
	}

} // namespace Shalltear

SLT_REGISTER_TYPE(Shalltear::MeshInstance)
SLT_REGISTER_TYPE(Shalltear::InstancedMeshRenderer)
