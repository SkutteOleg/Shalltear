#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Shalltear/Terrain/TerrainViewer.h"

#include "Draw/PatchRecords.h"
#include "Draw/Pools.h"
#include "Draw/TerrainGPU.h"
#include "TerrainRuntime.h"
#include "TerrainSettings.h"
#include "TerrainShaders.h"
#include "TerrainSystem.h"

#include <cmath>

namespace Shalltear {

	namespace {

		TerrainImpl::StoreSettings MakeStoreSettings(f32 fullDistance) {
			const TerrainImpl::TerrainSettings& settings = TerrainImpl::GetSettings();
			TerrainImpl::StoreSettings store;
			store.fullDistance = fullDistance;
			store.budget = settings.pageBudget;
			store.readsInFlight = settings.readsInFlight;
			store.uploadsPerFrame = settings.uploadsPerFrame;
			return store;
		}

		bool SameLiveSettings(const TerrainImpl::StoreSettings& a, const TerrainImpl::StoreSettings& b) {
			return a.fullDistance == b.fullDistance && a.readsInFlight == b.readsInFlight && a.uploadsPerFrame == b.uploadsPerFrame;
		}

		f32 ProfileLODBias() {
			const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
			return profile ? profile->lodBias : 1.0f;
		}

		struct EngineMaterial {
			Guid guid;
			const char* path;
			Handle<MaterialAsset> loaded;
			bool warned = false;
		};

		EngineMaterial _defaultMaterial{TerrainImpl::TerrainMaterial, "engine://Materials/Terrain.mat"};
		EngineMaterial _debugMaterial{TerrainImpl::DebugMaterial, "engine://Materials/TerrainDebug.mat"};
		EngineMaterial _wireMaterial{TerrainImpl::WireMaterial, "engine://Materials/TerrainWire.mat"};

		MaterialAsset* LoadEngineMaterial(EngineMaterial& material) {
			if (MaterialAsset* loaded = material.loaded.Get()) {
				return loaded;
			}
			Asset* asset = AssetDatabase::LoadAssetByGuid(material.guid);
			if (asset && asset->GetAssetTypeId() == StringHash("MaterialAsset")) {
				material.loaded = Handle<MaterialAsset>(static_cast<MaterialAsset*>(asset));
				return material.loaded.Get();
			}
			if (!material.warned) {
				material.warned = true;
				SLT_LOG_WARN("Terrain", "{} can't be loaded (terrains using it not drawn)", material.path);
			}
			return nullptr;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
		}

		u32 FillPlanes(const ProceduralContext& context, const Vec3& origin, const Vec3& viewpoint, TerrainImpl::SelectionView& view) {
			const Frustum frustum = Frustum::FromMatrix(context.GetProjection() * context.GetView());
			view.planeCount = 0;
			for (u32 side = Frustum::Left; side <= Frustum::Top; ++side) {
				Plane plane = frustum.planes[side];
				plane.distance += Vec3::Dot(plane.normal, origin);
				view.planes[view.planeCount++] = plane;
			}
			if (context.GetPass() == ProceduralPass::Shadow) {
				return view.planeCount;
			}
			Plane depth[2] = {frustum.planes[Frustum::NearZ], frustum.planes[Frustum::FarZ]};
			for (Plane& plane : depth) {
				plane.distance += Vec3::Dot(plane.normal, origin);
			}
			const Plane& far = depth[0].SignedDistance(viewpoint) > depth[1].SignedDistance(viewpoint) ? depth[0] : depth[1];
			if (std::isfinite(far.distance) && far.SignedDistance(viewpoint) > 0.0f) {
				view.planes[view.planeCount++] = far;
			}
			return view.planeCount;
		}

	} // anonymous namespace

	Terrain::~Terrain() {
		DropRuntime();
	}

	void Terrain::SetAsset(const Handle<TerrainAsset>& asset) {
		if (asset.Get() != _asset.Get()) {
			DropRuntime();
		}
		_asset = asset;
	}

	void Terrain::OnEnable() {
		ProceduralRenderer::OnEnable();
		TerrainImpl::AddTerrain(this);
	}

	void Terrain::OnDisable() {
		TerrainImpl::RemoveTerrain(this);
		DropRuntime();
		ProceduralRenderer::OnDisable();
	}

	void Terrain::DropRuntime() {
		if (_runtime) {
			Delete(_runtime);
			_runtime = nullptr;
		}
		_triedAsset = nullptr;
		_triedRevision = 0;
	}

	void Terrain::TickStore(f32 deltaSeconds) {
		SLT_PROFILE_ZONE("Terrain.Tick");
		const TerrainAsset* asset = _asset.Get();
		if (!asset) {
			if (_runtime || _triedAsset) {
				DropRuntime();
			}
			return;
		}
		const TerrainImpl::StoreSettings settings =
			MakeStoreSettings(TerrainImpl::ScaledFullDistance(_fullResolutionDistance, ProfileLODBias(), asset->spacing));
		if (!_runtime) {
			const u64 revision = TerrainImpl::GetSourceFactoryRevision();
			if (_triedAsset == asset && _triedRevision == revision) {
				return;
			}
			_triedAsset = asset;
			_triedRevision = revision;
			TerrainImpl::IPageSource* source = TerrainImpl::CreateSource(*asset);
			if (!source) {
				return;
			}
			_runtime = New<TerrainImpl::TerrainRuntime>(MemTag::Scene, source, settings);
		} else if (!SameLiveSettings(_runtime->GetStore().GetSettings(), settings)) {
			_runtime->GetStore().SetSettings(settings);
		}
		if (!_runtime->Initialize(_draw)) {
			return;
		}

		Vec3 origin{};
		if (Handle<SceneObject> owner = GetOwner()) {
			origin = owner->GetWorldPosition();
		}
		const u32 viewers = TerrainViewer::GetEnabledCount();
		for (u32 index = 0; index < viewers; ++index) {
			const TerrainViewer* viewer = TerrainViewer::GetEnabled(index);
			if (!viewer || !viewer->pages) {
				continue;
			}
			if (Handle<SceneObject> object = viewer->GetOwner()) {
				_runtime->AddViewer(TerrainImpl::StoreViewer{object->GetWorldPosition() - origin, viewer->radiusScale});
			}
		}
		_runtime->Tick(deltaSeconds, _draw);
	}

	MaterialAsset* Terrain::ResolveMaterial() {
		if (static_cast<TerrainImpl::TerrainDebugView>(_debugView) >= TerrainImpl::TerrainDebugView::Levels) {
			return LoadEngineMaterial(_debugMaterial);
		}
		if (MaterialAsset* material = _material.Get()) {
			return material;
		}
		return LoadEngineMaterial(_defaultMaterial);
	}

	void Terrain::Declare(ProceduralPlan& plan) {
		TerrainImpl::TerrainRuntime* runtime = _runtime;
		const TerrainAsset* asset = _asset.Get();
		if (!_draw || !runtime || !asset || !runtime->BeginFrame(asset->layers)) {
			return;
		}
		MaterialAsset* material = runtime->GetPools()->GetMaterial(ResolveMaterial());
		AABB bounds;
		if (!material || !runtime->GetBounds(bounds)) {
			return;
		}
		const Vec3 origin = OriginOf(*this);
		bounds = AABB(bounds.min + origin, bounds.max + origin);
		plan.SetBounds(bounds);
		plan.AddItem(Handle<MaterialAsset>(material), bounds.Center(), _castShadows == ShadowCasting::TwoSided ? ShadowCasting::On : _castShadows);
		plan.KeepInCameraDepth();
		plan.Read(runtime->GetPools()->GetHeights(), RHI::ResourceState::ShaderResource);
		if (static_cast<TerrainImpl::TerrainDebugView>(_debugView) != TerrainImpl::TerrainDebugView::Wireframe) {
			return;
		}
		RHI::Device* device = RenderSystem::GetDevice();
		if (!device || !device->SupportsFillMode(RHI::FillMode::Wireframe)) {
			return;
		}
		if (MaterialAsset* wire = LoadEngineMaterial(_wireMaterial)) {
			plan.AddItem(Handle<MaterialAsset>(wire), bounds.Center(), ShadowCasting::Off);
			plan.Read(runtime->GetPools()->GetHeights(), RHI::ResourceState::ShaderResource);
		}
	}

	void Terrain::Record(ProceduralContext& context) {
		SLT_PROFILE_ZONE("Terrain.Record");
		TerrainImpl::TerrainRuntime* runtime = _runtime;
		RHI::Device* device = RenderSystem::GetDevice();
		if (!runtime || !device || !runtime->GetPools() || runtime->GetPageTable() == 0) {
			return;
		}
		const ProceduralLODView& lod = context.GetLODView();
		const Vec3 origin = OriginOf(*this);
		const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
		const f32 pixelError = Math::Clamp(_pixelError, 1.0f, 32.0f);
		TerrainImpl::SelectionView view = TerrainImpl::MakeSelectionView(lod, origin, _fullResolutionDistance, pixelError, profile ? profile->lodBias : 1.0f,
																		 profile ? profile->maximumLODLevel : 0, runtime->GetStore().GetGrid().spacing);
		FillPlanes(context, origin, view.viewpoint, view);
		runtime->NoteView(view.viewpoint);
		const std::span<const TerrainImpl::SelectedPatch> patches = runtime->Select(view);
		if (patches.empty()) {
			return;
		}
		RHI::TransientAllocation records = device->AllocateTransient(sizeof(TerrainImpl::GPUTerrainPatch) * patches.size(), 16);
		const RHI::BufferHandle grid = TerrainImpl::TerrainPools::GetGrid();
		if (!records.IsValid() || !grid.IsValid()) {
			return;
		}

		const TerrainImpl::TerrainGrid& terrainGrid = runtime->GetStore().GetGrid();
		TerrainImpl::WritePatchRecords(patches, terrainGrid, origin, lod, pixelError, static_cast<TerrainImpl::GPUTerrainPatch*>(records.cpu));

		TerrainImpl::GPUTerrainPush push;
		push.patches = device->GetBufferDeviceAddress(records.buffer) + records.offset;
		push.pages = runtime->GetPageTable();
		push.spacing = terrainGrid.spacing;
		push.heightStep = terrainGrid.heightStep;
		push.heightBase = terrainGrid.heightBase;
		push.fullDistance = view.fullDistance;
		push.errorScale = lod.scale / pixelError;
		push.cellScale = lod.scale;
		push.flags = (lod.perspective ? 0u : TerrainImpl::FLAG_ORTHOGRAPHIC) | (static_cast<u32>(_debugView) << TerrainImpl::DEBUG_VIEW_SHIFT);
		push.value = context.GetValue();
		push.drawLayers = GetRenderingLayerMask();
		const f64 cameraFromTerrain[3] = {static_cast<f64>(lod.origin.x) - static_cast<f64>(origin.x), static_cast<f64>(lod.origin.y) - static_cast<f64>(origin.y),
										  static_cast<f64>(lod.origin.z) - static_cast<f64>(origin.z)};
		push.layers = runtime->GetPools()->WriteLayerTable(cameraFromTerrain);
		push.layerDistance = _layerDistance;
		push.heightTransition = _heightTransition;
		context.DrawIndexed({reinterpret_cast<const u8*>(&push), sizeof(push)}, grid, TerrainImpl::GRID_INDEX_COUNT,
							static_cast<u32>(patches.size()));
	}

	namespace TerrainImpl {

		void TerrainAccess::Tick(Terrain& terrain, f32 deltaSeconds) {
			terrain.TickStore(deltaSeconds);
		}

		TerrainRuntime* TerrainAccess::GetRuntime(Terrain& terrain) {
			return terrain._runtime;
		}

		void TerrainAccess::SetCastShadows(Terrain& terrain, ShadowCasting casting) {
			terrain._castShadows = casting;
		}

		void TerrainAccess::SetFullResolutionDistance(Terrain& terrain, f32 distance) {
			terrain._fullResolutionDistance = distance;
		}

		void TerrainAccess::SetLayerDistance(Terrain& terrain, f32 distance) {
			terrain._layerDistance = distance;
		}

		void TerrainAccess::SetHeightTransition(Terrain& terrain, f32 transition) {
			terrain._heightTransition = transition;
		}

		void TerrainAccess::SetMaterial(Terrain& terrain, const Handle<MaterialAsset>& material) {
			terrain._material = material;
		}

		void TerrainAccess::SetDraw(Terrain& terrain, bool draw) {
			terrain._draw = draw;
		}

		void TerrainAccess::SetPixelError(Terrain& terrain, f32 pixels) {
			terrain._pixelError = pixels;
		}

		void TerrainAccess::SetDebugView(Terrain& terrain, TerrainDebugView view) {
			terrain._debugView = static_cast<u8>(view);
		}

		TerrainDebugView TerrainAccess::GetDebugView(const Terrain& terrain) {
			return static_cast<TerrainDebugView>(terrain._debugView);
		}

		void TerrainAccess::RestoreDevice(Terrain& terrain) {
			if (terrain._runtime) {
				terrain._runtime->RestoreDevice();
			}
		}

	} // namespace TerrainImpl

} // namespace Shalltear
