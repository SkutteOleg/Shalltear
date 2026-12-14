#pragma once

#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include <span>

namespace Shalltear {

	namespace TerrainImpl {
		class TerrainRuntime;
		struct TerrainAccess;
	} // namespace TerrainImpl

	inline constexpr u8 NO_TERRAIN_LAYER = 255;
	inline constexpr u32 TERRAIN_PAGE_CELLS = 256;
	inline constexpr u32 TERRAIN_PAGE_SAMPLES = TERRAIN_PAGE_CELLS + 1;

	struct TerrainPageCoord {
		i32 x = 0;
		i32 z = 0;
	};

	struct TerrainSample {
		f32 height = 0.0f;
		Vec3 normal{0.0f, 1.0f, 0.0f};
		// place in the terrain asset's layers
		u8 layer = NO_TERRAIN_LAYER;
		u8 level = 0;
		bool hole = false;
	};

	struct TerrainHit {
		Vec3 point{};
		Vec3 normal{0.0f, 1.0f, 0.0f};
		f32 distance = 0.0f;
		u8 layer = NO_TERRAIN_LAYER;
	};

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
		SLT_REFLECT_FIELD(_loadOnStart)
		SLT_END_REFLECT()

		Terrain() = default;
		~Terrain() override;

		Handle<TerrainAsset> GetAsset() const { return _asset; }
		void SetAsset(const Handle<TerrainAsset>& asset);

		bool GetDraw() const { return _draw; }
		void SetDraw(bool draw) { _draw = draw; }
		f32 GetPixelError() const { return _pixelError; }
		void SetPixelError(f32 pixels);
		f32 GetFullResolutionDistance() const { return _fullResolutionDistance; }
		void SetFullResolutionDistance(f32 meters);
		f32 GetLayerDistance() const { return _layerDistance; }
		void SetLayerDistance(f32 meters);
		f32 GetHeightTransition() const { return _heightTransition; }
		void SetHeightTransition(f32 transition);
		ShadowCasting GetCastShadows() const { return _castShadows; }
		void SetCastShadows(ShadowCasting mode) { _castShadows = mode; }
		Handle<MaterialAsset> GetMaterial() const { return _material; }
		void SetMaterial(const Handle<MaterialAsset>& material) { _material = material; }
		bool GetLoadOnStart() const { return _loadOnStart; }
		void SetLoadOnStart(bool load) { _loadOnStart = load; }

		// level 0 when resident, else finest resident level
		bool Sample(const Vec3& worldPosition, TerrainSample& out) const;
		// false over a hole or with no resident page
		bool SampleHeight(const Vec3& worldPosition, f32& outHeight) const;
		// false over a hole or without level 0
		bool SampleLayer(const Vec3& worldPosition, Handle<TerrainLayer>& outLayer) const;
		bool Raycast(const Ray& ray, f32 maxDistance, TerrainHit& out) const;

		bool IsRegionLoaded(const Vec3& center, f32 radius) const;
		// blocks until level 0 is resident, then held 2 s
		bool LoadRegion(const Vec3& center, f32 radius, f32 timeoutSeconds = 10.0f);
		// invalid until pages load
		AABB GetWorldBounds() const;
		u32 GetResidentPageCount() const;
		u32 GetWantedPageCount() const;

		f32 GetCollisionDistance() const { return _collisionDistance; }
		void SetCollisionDistance(f32 meters);
		u32 GetCollisionPageCount() const;
		bool GetCollisionPage(u32 index, TerrainPageCoord& out) const;
		f32 GetPageSize() const;
		bool IsPageLoaded(i32 pageX, i32 pageZ) const;
		// heights in rows of TERRAIN_PAGE_SAMPLES, surface in rows of TERRAIN_PAGE_CELLS
		bool CopyPage(i32 pageX, i32 pageZ, std::span<u16> heights, std::span<u8> surface) const;
		bool ReadPage(i32 pageX, i32 pageZ, std::span<u16> heights, std::span<u8> surface);

		static u32 GetEnabledCount();
		static Terrain* GetEnabled(u32 index);
		// null when no enabled terrain is over the point
		static Terrain* FindAt(const Vec3& worldPosition);

		void Declare(ProceduralPlan& plan) override;
		void Record(ProceduralContext& context) override;
	protected:
		void OnEnable() override;
		void OnDisable() override;
	private:
		friend struct TerrainImpl::TerrainAccess;

		void TickStore(f32 deltaSeconds);
		void LoadAroundViewers();
		void PublishRegionChanges();
		void DropRuntime(bool publish);
		MaterialAsset* ResolveMaterial();

		Handle<TerrainAsset> _asset;
		Handle<MaterialAsset> _material;
		bool _draw = true;
		f32 _pixelError = 2.0f;
		f32 _fullResolutionDistance = 256.0f;
		f32 _layerDistance = 384.0f;
		f32 _heightTransition = 0.0f;
		f32 _collisionDistance = 0.0f;
		ShadowCasting _castShadows = ShadowCasting::On;
		bool _loadOnStart = true;
		u8 _debugView = 0;

		TerrainImpl::TerrainRuntime* _runtime = nullptr;
		const TerrainAsset* _triedAsset = nullptr;
		u64 _triedRevision = 0;
		u64 _layoutRevision = 0;
		bool _startPending = false;
	};

} // namespace Shalltear
