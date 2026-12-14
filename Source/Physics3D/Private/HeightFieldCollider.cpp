#include "Shalltear/Physics3D/HeightFieldCollider.h"

#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "HeightFields.h"
#include "PhysicsWorld.h"

#include <algorithm>
#include <cmath>

namespace Shalltear {

	namespace Physics3DImpl {

		namespace {

			constexpr u32 MAX_SAMPLES = 4097;
			constexpr f32 HEIGHT_UNITS = 65535.0f;

			bool Finite(f32 value) {
				return std::isfinite(value);
			}

			void RunBuild(HeightFieldBuild& build) {
				const HeightFieldLayout& layout = build.layout;
				const size_t count = static_cast<size_t>(layout.samplesX) * static_cast<size_t>(layout.samplesZ);
				Vector<f32> heights(count, 0.0f, GetMemoryResource(MemTag::Physics));
				for (size_t index = 0; index < count; ++index) {
					// 1/2 step up, truncated in backend to each sample
					heights[index] = layout.heightStep * (static_cast<f32>(build.heights[index]) + 0.5f);
				}
				u8 largest = 0;
				for (const u8 cell : build.cells) {
					if (cell != HEIGHT_FIELD_OPEN_CELL && cell > largest) {
						largest = cell;
					}
				}

				PhysicsBackend::HeightFieldDef def;
				def.heights = heights.data();
				def.cells = build.cells.empty() ? nullptr : build.cells.data();
				def.samplesX = layout.samplesX;
				def.samplesZ = layout.samplesZ;
				def.spacing = layout.spacing;
				def.maxHeight = layout.heightStep * HEIGHT_UNITS;
				build.data = PhysicsBackend::CreateHeightField(def);
				build.surfaceCount = static_cast<u32>(largest) + 1;

				Vector<u16>(GetMemoryResource(MemTag::Physics)).swap(build.heights);
				Vector<u8>(GetMemoryResource(MemTag::Physics)).swap(build.cells);
				build.done.store(true, std::memory_order_release);
			}

		} // anonymous namespace

		bool IsLayoutUsable(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells) {
			if (layout.samplesX < 2 || layout.samplesZ < 2 || layout.samplesX > MAX_SAMPLES || layout.samplesZ > MAX_SAMPLES) {
				return false;
			}
			const size_t samples = static_cast<size_t>(layout.samplesX) * static_cast<size_t>(layout.samplesZ);
			const size_t cellCount = static_cast<size_t>(layout.samplesX - 1) * static_cast<size_t>(layout.samplesZ - 1);
			if (heights.size() != samples || (!cells.empty() && cells.size() != cellCount)) {
				return false;
			}
			return Finite(layout.spacing) && layout.spacing > 0.0f && Finite(layout.heightStep) && layout.heightStep > 0.0f &&
				   Finite(layout.heightStep * HEIGHT_UNITS) && Finite(layout.heightBase) && Finite(layout.position.x) &&
				   Finite(layout.position.y) && Finite(layout.position.z);
		}

		HeightFieldBuild* StartBuild(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells) {
			HeightFieldBuild* build = New<HeightFieldBuild>(MemTag::Physics);
			build->layout = layout;
			build->heights.assign(heights.begin(), heights.end());
			build->cells.assign(cells.begin(), cells.end());
			if (JobSystem::GetWorkerCount() == 0) {
				RunBuild(*build);
				return build;
			}
			build->job = JobSystem::Submit([build]() { RunBuild(*build); });
			return build;
		}

		void FinishBuild(HeightFieldBuild& build) {
			while (!build.done.load(std::memory_order_acquire)) {
				JobSystem::WaitFor(build.job);
			}
		}

		void FreeBuild(HeightFieldBuild* build) {
			if (!build) {
				return;
			}
			FinishBuild(*build);
			PhysicsBackend::DestroyHeightField(build->data);
			Delete(build);
		}

		HeightFieldRecord* FindRecord(const HeightFieldSet& set, u32 id) {
			for (HeightFieldRecord* record : set.records) {
				if (record->id == id) {
					return record;
				}
			}
			return nullptr;
		}

		bool HasPrototypeColliders(const SceneObject& node) {
			Vector<Handle<Collider>> colliders{GetMemoryResource(MemTag::Physics)};
			node.GetComponents(colliders);
			for (const Handle<Collider>& collider : colliders) {
				const Collider* live = collider.Get();
				if (live && !TypeRegistry::IsDerivedFrom(live->GetType(), HeightFieldCollider::GetReflectType())) {
					return true;
				}
			}
			for (u32 child = 0; child < node.GetChildCount(); ++child) {
				const SceneObject* next = node.GetChild(child).Get();
				if (next && HasPrototypeColliders(*next)) {
					return true;
				}
			}
			return false;
		}

		u32 CountFields(const HeightFieldSet& set) {
			return static_cast<u32>(std::count_if(set.records.begin(), set.records.end(), [](const HeightFieldRecord* record) { return !record->prototyped; }));
		}

		Vec3 FieldOrigin(const HeightFieldLayout& layout) {
			return Vec3{layout.position.x, layout.position.y + layout.heightBase, layout.position.z};
		}

	} // namespace Physics3DImpl

	namespace {

		void WarnUnusable(const HeightFieldCollider& collider, const HeightFieldLayout& layout, size_t heights, size_t cells) {
			const SceneObject* owner = collider.GetOwner().Get();
			SLT_LOG_WARN("Physics", "'{}' has a height field with an unusable layout ({} by {} samples, {} heights, {} cells, spacing {}, height step {})",
						 owner ? owner->name : str("<destroyed>"), layout.samplesX, layout.samplesZ, heights, cells, layout.spacing,
						 layout.heightStep);
		}

	} // anonymous namespace

	HeightFieldCollider::~HeightFieldCollider() {
		if (!_set) {
			return;
		}
		GetPhysicsWorld().RemoveCollider(*this);
		for (Physics3DImpl::HeightFieldRecord* record : _set->records) {
			Physics3DImpl::FreeBuild(record->build);
			PhysicsBackend::DestroyHeightField(record->data);
			Delete(record);
		}
		Delete(_set);
		_set = nullptr;
	}

	u32 HeightFieldCollider::AddField(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells) {
		if (!Physics3DImpl::IsLayoutUsable(layout, heights, cells)) {
			WarnUnusable(*this, layout, heights.size(), cells.size());
			return 0;
		}
		if (!_set) {
			_set = New<Physics3DImpl::HeightFieldSet>(MemTag::Physics);
		}
		Physics3DImpl::HeightFieldRecord* record = New<Physics3DImpl::HeightFieldRecord>(MemTag::Physics);
		if (_set->nextId == 0) {
			_set->nextId = 1;
		}
		record->id = _set->nextId++;
		record->layout = layout;
		record->build = Physics3DImpl::StartBuild(layout, heights, cells);
		++_set->builds;
		_set->records.push_back(record);
		_fieldCount = Physics3DImpl::CountFields(*_set);
		GetPhysicsWorld().NoteFieldBuild(*this);
		return record->id;
	}

	bool HeightFieldCollider::ReplaceField(u32 field, const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells) {
		Physics3DImpl::HeightFieldRecord* record = _set ? Physics3DImpl::FindRecord(*_set, field) : nullptr;
		if (!record || record->prototyped) {
			return false;
		}
		if (!Physics3DImpl::IsLayoutUsable(layout, heights, cells)) {
			WarnUnusable(*this, layout, heights.size(), cells.size());
			return false;
		}
		if (record->build) {
			Physics3DImpl::FreeBuild(record->build);
			--_set->builds;
		}
		record->build = Physics3DImpl::StartBuild(layout, heights, cells);
		++_set->builds;
		GetPhysicsWorld().NoteFieldBuild(*this);
		return true;
	}

	bool HeightFieldCollider::RemoveField(u32 field) {
		if (!_set) {
			return false;
		}
		auto found = std::find_if(_set->records.begin(), _set->records.end(),
								  [field](const Physics3DImpl::HeightFieldRecord* record) { return record->id == field && !record->prototyped; });
		if (found == _set->records.end()) {
			return false;
		}
		Physics3DImpl::HeightFieldRecord* record = *found;
		GetPhysicsWorld().DetachField(*this, *record);
		if (record->build) {
			Physics3DImpl::FreeBuild(record->build);
			--_set->builds;
		}
		PhysicsBackend::DestroyHeightField(record->data);
		Delete(record);
		_set->records.erase(found);
		_fieldCount = Physics3DImpl::CountFields(*_set);
		return true;
	}

	void HeightFieldCollider::ClearFields() {
		for (size_t at = _set ? _set->records.size() : 0; at-- > 0;) {
			if (!_set->records[at]->prototyped) {
				RemoveField(_set->records[at]->id);
			}
		}
	}

	bool HeightFieldCollider::HasField(u32 field) const {
		const Physics3DImpl::HeightFieldRecord* record = _set ? Physics3DImpl::FindRecord(*_set, field) : nullptr;
		return record && !record->prototyped;
	}

	bool HeightFieldCollider::GetFieldLayout(u32 field, HeightFieldLayout& out) const {
		const Physics3DImpl::HeightFieldRecord* record = _set ? Physics3DImpl::FindRecord(*_set, field) : nullptr;
		if (!record || record->prototyped) {
			return false;
		}
		out = record->build ? record->build->layout : record->layout;
		return true;
	}

	bool HeightFieldCollider::GetFieldHeight(u32 field, u32 sampleX, u32 sampleZ, f32& outHeight) const {
		if (!_set || !Physics3DImpl::FindRecord(*_set, field)) {
			return false;
		}
		GetPhysicsWorld().FlushFields(const_cast<HeightFieldCollider&>(*this));
		const Physics3DImpl::HeightFieldRecord* record = Physics3DImpl::FindRecord(*_set, field);
		if (!record || !record->data || sampleX >= record->layout.samplesX || sampleZ >= record->layout.samplesZ) {
			return false;
		}
		outHeight = Physics3DImpl::FieldOrigin(record->layout).y + PhysicsBackend::GetHeightFieldHeight(record->data, sampleX, sampleZ);
		return true;
	}

	void HeightFieldCollider::SetCellMaterials(std::span<const Handle<PhysicsMaterial>> materials) {
		_cellMaterials.assign(materials.begin(), materials.end());
		GetPhysicsWorld().PushFieldSurfaces(*this);
	}

	u32 HeightFieldCollider::AddPrototypeShapes(Handle<SceneObject> prototype, const Vec3& position, const Quat& rotation, const Vec3& scale) {
		if (!prototype.IsValid() || !Physics3DImpl::HasPrototypeColliders(*prototype)) {
			return 0;
		}
		if (!_set) {
			_set = New<Physics3DImpl::HeightFieldSet>(MemTag::Physics);
		}
		Physics3DImpl::HeightFieldRecord* record = New<Physics3DImpl::HeightFieldRecord>(MemTag::Physics);
		if (_set->nextId == 0) {
			_set->nextId = 1;
		}
		record->id = _set->nextId++;
		record->prototyped = true;
		record->prototype = prototype;
		record->position = position;
		record->rotation = rotation;
		record->scale = scale;
		_set->records.push_back(record);
		++_prototypeCount;
		GetPhysicsWorld().AttachPrototypeShapes(*this, *record);
		return record->id;
	}

	bool HeightFieldCollider::RemovePrototypeShapes(u32 shapes) {
		if (!_set) {
			return false;
		}
		auto found = std::find_if(_set->records.begin(), _set->records.end(),
								  [shapes](const Physics3DImpl::HeightFieldRecord* record) { return record->id == shapes && record->prototyped; });
		if (found == _set->records.end()) {
			return false;
		}
		Physics3DImpl::HeightFieldRecord* record = *found;
		GetPhysicsWorld().DetachField(*this, *record);
		Delete(record);
		_set->records.erase(found);
		--_prototypeCount;
		return true;
	}

	bool HeightFieldCollider::DescribeShape(const Vec3&, PhysicsShapeRequest&) const {
		return false;
	}

} // namespace Shalltear
