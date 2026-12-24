#pragma once

#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Scene/Component.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"

namespace Shalltear {

	class SHALLTEAR_TERRAIN_API TerrainViewer : public Component {
	public:
		SLT_REFLECT_COMPONENT(TerrainViewer, Component)
		SLT_REFLECT_FIELD(pages)
		SLT_REFLECT_FIELD(collision)
		SLT_REFLECT_FIELD(radiusScale, SLT_RANGE(0.0f, 4.0f))
		SLT_END_REFLECT()

		TerrainViewer() = default;
		~TerrainViewer() override;

		bool pages = true;
		bool collision = true;
		f32 radiusScale = 1.0f;

		static u32 GetEnabledCount();
		static TerrainViewer* GetEnabled(u32 index);
	protected:
		void OnEnable() override;
		void OnDisable() override;
	};

} // namespace Shalltear
