#pragma once

#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"
#include "Shalltear/Terrain/TerrainAsset.h"

namespace Shalltear {

	namespace TerrainImpl {
		class TerrainRuntime;
		struct TerrainAccess;
	} // namespace TerrainImpl

	class SHALLTEAR_TERRAIN_API Terrain : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(Terrain, ProceduralRenderer)
		SLT_REFLECT_FIELD(_asset)
		SLT_REFLECT_FIELD(_draw)
		SLT_REFLECT_FIELD(_pixelError, SLT_RANGE(1.0f, 32.0f))
		SLT_REFLECT_FIELD(_fullResolutionDistance, SLT_RANGE(16.0f, 16384.0f))
		SLT_REFLECT_FIELD(_layerDistance, SLT_RANGE(0.0f, 16384.0f))
		SLT_REFLECT_FIELD(_heightTransition, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(_castShadows)
		SLT_REFLECT_FIELD(_material)
		SLT_END_REFLECT()

		Terrain() = default;
		~Terrain() override;

		Handle<TerrainAsset> GetAsset() const { return _asset; }
		void SetAsset(const Handle<TerrainAsset>& asset);

		void Declare(ProceduralPlan& plan) override;
		void Record(ProceduralContext& context) override;
	protected:
		void OnEnable() override;
		void OnDisable() override;
	private:
		friend struct TerrainImpl::TerrainAccess;

		void TickStore(f32 deltaSeconds);
		void DropRuntime();
		MaterialAsset* ResolveMaterial();

		Handle<TerrainAsset> _asset;
		Handle<MaterialAsset> _material;
		bool _draw = true;
		f32 _pixelError = 2.0f;
		f32 _fullResolutionDistance = 256.0f;
		f32 _layerDistance = 384.0f;
		f32 _heightTransition = 0.0f;
		ShadowCasting _castShadows = ShadowCasting::On;
		u8 _debugView = 0;

		TerrainImpl::TerrainRuntime* _runtime = nullptr;
		const TerrainAsset* _triedAsset = nullptr;
		u64 _triedRevision = 0;
	};

} // namespace Shalltear
