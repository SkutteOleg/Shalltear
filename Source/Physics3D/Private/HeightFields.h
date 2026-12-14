#pragma once

// package private and never included by a public header

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Jobs/Job.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Physics3D/HeightFieldCollider.h"

#include "PhysicsBackend.h"

#include <atomic>
#include <span>

namespace Shalltear::Physics3DImpl {

	struct HeightFieldBuild {
		HeightFieldLayout layout;
		Vector<u16> heights{GetMemoryResource(MemTag::Physics)};
		Vector<u8> cells{GetMemoryResource(MemTag::Physics)};
		PhysicsBackend::HeightFieldData* data = nullptr;
		u32 surfaceCount = 1;
		JobHandle job;
		std::atomic<bool> done{false};
	};

	struct HeightFieldRecord {
		u32 id = 0;
		HeightFieldLayout layout;
		PhysicsBackend::HeightFieldData* data = nullptr;
		u32 surfaceCount = 1;
		PhysicsBackend::BodyHandle body;
		PhysicsBackend::ShapeHandle shape;
		// pending data, swapped in once built
		HeightFieldBuild* build = nullptr;
	};

	struct HeightFieldSet {
		Vector<HeightFieldRecord*> records{GetMemoryResource(MemTag::Physics)};
		u32 nextId = 1;
		u32 builds = 0;
		u32 shapes = 0;
		bool inWorld = false;
		bool refused = false;
		Vec3 syncedPosition{};
	};

	bool IsLayoutUsable(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells);
	HeightFieldBuild* StartBuild(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells);
	void FinishBuild(HeightFieldBuild& build);
	void FreeBuild(HeightFieldBuild* build);
	HeightFieldRecord* FindRecord(const HeightFieldSet& set, u32 id);
	Vec3 FieldOrigin(const HeightFieldLayout& layout);

} // namespace Shalltear::Physics3DImpl
