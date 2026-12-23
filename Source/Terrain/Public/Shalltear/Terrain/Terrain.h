#pragma once

#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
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
		struct DetailState;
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

	struct TerrainTree {
		u64 id = 0;
		u32 kind = 0;
		Vec3 position{};
		// yaw in degrees
		f32 rotation = 0.0f;
		f32 widthScale = 1.0f;
		f32 heightScale = 1.0f;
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
		SLT_REFLECT_FIELD(_drawDetailsAndTrees, SLT_HEADER("Details and Trees"))
		SLT_REFLECT_FIELD(_detailDistance, SLT_RANGE(0.0f, 1000.0f))
		SLT_REFLECT_FIELD(_detailDensityScale, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(_treeDistance, SLT_RANGE(0.0f, 16384.0f))
		SLT_REFLECT_FIELD(_windSpeed, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(_windSize, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(_windBending, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(_windTint)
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
		bool GetDrawDetailsAndTrees() const { return _drawDetailsAndTrees; }
		void SetDrawDetailsAndTrees(bool draw) { _drawDetailsAndTrees = draw; }
		f32 GetDetailDistance() const { return _detailDistance; }
		void SetDetailDistance(f32 meters);
		f32 GetDetailDensityScale() const { return _detailDensityScale; }
		void SetDetailDensityScale(f32 scale);
		f32 GetTreeDistance() const { return _treeDistance; }
		void SetTreeDistance(f32 meters);
		// trees of each tile loaded regardless of views, drawn within Tree Distance
		bool GetLoadAllTrees() const { return _loadAllTrees; }
		void SetLoadAllTrees(bool load) { _loadAllTrees = load; }
		f32 GetWindSpeed() const { return _windSpeed; }
		void SetWindSpeed(f32 speed);
		f32 GetWindSize() const { return _windSize; }
		void SetWindSize(f32 size);
		f32 GetWindBending() const { return _windBending; }
		void SetWindBending(f32 bending);
		Color GetWindTint() const { return _windTint; }
		void SetWindTint(Color tint) { _windTint = tint; }
		u32 GetDetailInstanceCount() const;

		// shown trees of loaded cells, trunk within radius in x/z
		void FindTrees(const Vec3& center, f32 radius, Vector<TerrainTree>& out) const;
		// not saved, cleared when cell unloads
		bool SetTreeHidden(u64 id, bool hidden);
		bool IsTreeHidden(u64 id) const;
		u32 GetTreeCount() const;
		u64 GetTreeRevision() const;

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
		void RecordView(ComputeContext& context, const ProceduralView& view) override;
		u64 GetCasterRevision(const ProceduralLODView& lod, f32 texelMeters) override;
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
		u64 HashGround() const;
		void TickDetails();
		bool FinishDetails(f64 timeoutSeconds);
		void DeclareDetails(ProceduralPlan& plan, const AABB& bounds);
		bool RecordDetails(ProceduralContext& context);
		bool CastsDetails() const;
		void DropDetails();
		void TickTrees();
		bool FinishTrees(f64 timeoutSeconds);

		Handle<TerrainAsset> _asset;
		Handle<MaterialAsset> _material;
		bool _draw = true;
		f32 _pixelError = 2.0f;
		f32 _fullResolutionDistance = 256.0f;
		f32 _layerDistance = 384.0f;
		f32 _heightTransition = 0.0f;
		f32 _collisionDistance = 0.0f;
		bool _loadAllTrees = false;
		ShadowCasting _castShadows = ShadowCasting::On;
		bool _loadOnStart = true;
		u8 _debugView = 0;
		bool _drawDetailsAndTrees = true;
		f32 _detailDistance = 80.0f;
		f32 _detailDensityScale = 1.0f;
		f32 _treeDistance = 1000.0f;
		f32 _windSpeed = 0.5f;
		f32 _windSize = 0.5f;
		f32 _windBending = 0.5f;
		Color _windTint = Color(0.95f, 0.91f, 0.68f);
		TerrainImpl::DetailState* _detailState = nullptr;

		TerrainImpl::TerrainRuntime* _runtime = nullptr;
		const TerrainAsset* _triedAsset = nullptr;
		u64 _triedRevision = 0;
		u64 _layoutRevision = 0;
		bool _startPending = false;
	};

} // namespace Shalltear
