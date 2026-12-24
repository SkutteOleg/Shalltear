#pragma once

#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"

namespace Shalltear {

	// GPUPerDraw's 1st 112 B, tint in w (must match ShalltearInstanceColor)
	struct InstanceRecord {
		Mat4 world;
		Vec4 normalMatrix0;
		Vec4 normalMatrix1;
		Vec4 normalMatrix2;
	};
	static_assert(sizeof(InstanceRecord) == 112);

	struct InstanceBatch::Cache {
		// front-facing instances, then mirrored ones from mirroredFirst
		Vector<InstanceRecord> records{GetMemoryResource(MemTag::Graphics)};
		u32 mirroredFirst = 0;
		Mat4 ownerWorld = Mat4::Identity();
		// unique among batches
		u64 revision = 0;
		AABB localBounds = AABB::Empty();
		const MeshAsset* boundsMesh = nullptr;
		AABB meshBounds = AABB::Empty();
		bool recordsValid = false;
		bool boundsValid = false;
	};

	namespace GraphicsInternal {

		struct InstanceBatchAccess {
			static const InstanceBatch::Cache& CacheOf(const InstanceBatch& batch) { return *batch._cache; }
			static u64 RendererOf(const InstanceBatch& batch) { return batch._renderer; }
			static void Prepare(InstanceBatch& batch);
			static void Sync(InstancedMeshRenderer& renderer) { renderer.Sync(); }
		};

		bool RegisterInstanceBatch(InstanceBatch& batch);
		void UnregisterInstanceBatch(InstanceBatch& batch);
		void RegisterInstancedRenderer(Handle<InstancedMeshRenderer> renderer);
		void UnregisterInstancedRenderer(Handle<InstancedMeshRenderer> renderer);

	} // namespace GraphicsInternal

} // namespace Shalltear
