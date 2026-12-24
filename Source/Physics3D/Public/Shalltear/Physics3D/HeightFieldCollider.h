#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Quat.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/Physics3DAPI.h"
#include "Shalltear/Physics3D/PhysicsMaterial.h"

#include <span>

namespace Shalltear {

	namespace Physics3DImpl {
		struct HeightFieldSet;
	} // namespace Physics3DImpl

	inline constexpr u8 HEIGHT_FIELD_OPEN_CELL = 255;

	struct HeightFieldLayout {
		// collider-local position of sample (0, 0)
		Vec3 position{};
		u32 samplesX = 0;
		u32 samplesZ = 0;
		f32 spacing = 1.0f;
		f32 heightBase = 0.0f;
		f32 heightStep = 1.0f / 128.0f;
	};

	class SHALLTEAR_PHYSICS3D_API HeightFieldCollider : public Collider {
	public:
		SLT_REFLECT_COMPONENT(HeightFieldCollider, Collider)
		SLT_REFLECT_FIELD(_fieldCount, SLT_READONLY, SLT_TRANSIENT)
		SLT_END_REFLECT()

		HeightFieldCollider() = default;
		~HeightFieldCollider() override;

		// row-major heights (samplesX a row), cells 1 fewer a side
		u32 AddField(const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells = {});
		// old field in simulation until new one is built
		bool ReplaceField(u32 field, const HeightFieldLayout& layout, std::span<const u16> heights, std::span<const u8> cells = {});
		bool RemoveField(u32 field);
		void ClearFields();

		u32 GetFieldCount() const { return _fieldCount; }
		bool HasField(u32 field) const;
		bool GetFieldLayout(u32 field, HeightFieldLayout& out) const;
		// collider-local, as simulated
		bool GetFieldHeight(u32 field, u32 sampleX, u32 sampleZ, f32& outHeight) const;

		// Material for cell indices past end
		const Vector<Handle<PhysicsMaterial>>& GetCellMaterials() const { return _cellMaterials; }
		void SetCellMaterials(std::span<const Handle<PhysicsMaterial>> materials);

		// colliders on prototype and its children, read again at each attach
		u32 AddPrototypeShapes(Handle<SceneObject> prototype, const Vec3& position, const Quat& rotation, const Vec3& scale);
		bool RemovePrototypeShapes(u32 shapes);
		u32 GetPrototypeShapesCount() const { return _prototypeCount; }

		bool DescribeShape(const Vec3& lossyScale, PhysicsShapeRequest& out) const override;
	private:
		friend class Collider;
		friend class PhysicsWorld;

		Physics3DImpl::HeightFieldSet* _set = nullptr;
		Vector<Handle<PhysicsMaterial>> _cellMaterials{GetMemoryResource(MemTag::Physics)};
		u32 _fieldCount = 0;
		u32 _prototypeCount = 0;
	};

} // namespace Shalltear
