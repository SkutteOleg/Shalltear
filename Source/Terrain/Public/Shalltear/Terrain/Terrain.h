#pragma once

#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"
#include "Shalltear/Terrain/TerrainAsset.h"

namespace Shalltear {

	class SHALLTEAR_TERRAIN_API Terrain : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(Terrain, ProceduralRenderer)
		SLT_REFLECT_FIELD(_asset)
		SLT_END_REFLECT()

		Terrain() = default;
		~Terrain() override;

		Handle<TerrainAsset> GetAsset() const { return _asset; }
		void SetAsset(const Handle<TerrainAsset>& asset);

		void Declare(ProceduralPlan& plan) override;
		void Record(ProceduralContext& context) override;
	private:
		Handle<TerrainAsset> _asset;
	};

} // namespace Shalltear
