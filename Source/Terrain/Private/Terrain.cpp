#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics/Camera.h"
#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Shalltear/Terrain/TerrainEvents.h"
#include "Shalltear/Terrain/TerrainViewer.h"

#include "Assets/TileAssetAccess.h"
#include "Details/DetailState.h"
#include "Draw/PatchRecords.h"
#include "Draw/Pools.h"
#include "Draw/TerrainGPU.h"
#include "Queries/Queries.h"
#include "TerrainRuntime.h"
#include "TerrainSettings.h"
#include "TerrainShaders.h"
#include "TerrainSystem.h"

#include <algorithm>
#include <cmath>
#include <limits>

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

		constexpr f32 REGION_HOLD_SECONDS = 2.0f;

		struct PendingRegions {
			Vector<TerrainImpl::RegionChange> changes{GetMemoryResource(MemTag::Scene)};
			TerrainImpl::TerrainGrid grid;
			f32 pageSize = 0.0f;
		};

		void PublishRegions(Terrain& terrain, const PendingRegions& pending) {
			if (pending.changes.empty()) {
				return;
			}
			const Vec3 origin = OriginOf(terrain);
			const Handle<Terrain> handle(&terrain);
			const TerrainImpl::TerrainGrid& grid = pending.grid;
			for (const TerrainImpl::RegionChange& change : pending.changes) {
				const Vec3 low(static_cast<f32>(change.key.x) * pending.pageSize, grid.heightBase + static_cast<f32>(change.lowest) * grid.heightStep,
							   static_cast<f32>(change.key.z) * pending.pageSize);
				const Vec3 high(low.x + pending.pageSize, grid.heightBase + static_cast<f32>(change.highest) * grid.heightStep, low.z + pending.pageSize);
				TerrainRegionEvent payload;
				payload.terrain = handle;
				payload.bounds = AABB(low + origin, high + origin);
				const Event<TerrainRegionEvent>* event = &TerrainEvents::RegionUnloaded;
				if (change.changed) {
					event = &TerrainEvents::RegionChanged;
				} else if (change.loaded) {
					event = &TerrainEvents::RegionLoaded;
				}
				event->Publish(EventBus::GetGlobal(), payload);
			}
		}

		void TakeRegionChanges(TerrainImpl::PageStore& store, PendingRegions& out) {
			out.changes.assign(store.GetRegionChanges().begin(), store.GetRegionChanges().end());
			out.grid = store.GetGrid();
			out.pageSize = store.GetPageSize(0);
			store.ClearRegionChanges();
		}

		const TerrainImpl::PageStore* StoreOf(const TerrainImpl::TerrainRuntime* runtime) {
			return runtime && runtime->IsInitialized() ? &runtime->GetStore() : nullptr;
		}

		bool Finite(const Vec3& value) {
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		static_assert(TERRAIN_PAGE_CELLS == TerrainImpl::PAGE_CELLS);

		constexpr size_t PAGE_HEIGHT_COUNT = static_cast<size_t>(TERRAIN_PAGE_SAMPLES) * TERRAIN_PAGE_SAMPLES;
		constexpr size_t PAGE_CELL_COUNT = static_cast<size_t>(TERRAIN_PAGE_CELLS) * TERRAIN_PAGE_CELLS;

		bool CopyOut(const TerrainImpl::PageData& page, std::span<u16> heights, std::span<u8> surface) {
			if (heights.size() < PAGE_HEIGHT_COUNT || page.heights.size() < PAGE_HEIGHT_COUNT) {
				return false;
			}
			if (!surface.empty() && (surface.size() < PAGE_CELL_COUNT || page.surface.size() < PAGE_CELL_COUNT)) {
				return false;
			}
			std::copy_n(page.heights.begin(), PAGE_HEIGHT_COUNT, heights.begin());
			if (!surface.empty()) {
				std::copy_n(page.surface.begin(), PAGE_CELL_COUNT, surface.begin());
			}
			return true;
		}

		void AddTerrainViewers(TerrainImpl::TerrainRuntime& runtime, const Vec3& origin, f32 collisionDistance) {
			const u32 count = TerrainViewer::GetEnabledCount();
			for (u32 index = 0; index < count; ++index) {
				const TerrainViewer* viewer = TerrainViewer::GetEnabled(index);
				if (!viewer || (!viewer->pages && !viewer->collision)) {
					continue;
				}
				if (Handle<SceneObject> object = viewer->GetOwner()) {
					const f32 collision = viewer->collision ? collisionDistance * viewer->radiusScale : 0.0f;
					runtime.AddViewer(TerrainImpl::StoreViewer{object->GetWorldPosition() - origin, viewer->radiusScale, collision, viewer->pages});
				}
			}
		}

		void NoteCameras(TerrainImpl::TerrainRuntime& runtime, const Vec3& origin) {
			for (const Handle<Camera>& handle : RenderSystem::GetCameras()) {
				const Camera* camera = handle.Get();
				if (const Handle<SceneObject> object = camera ? camera->GetOwner() : Handle<SceneObject>{}) {
					runtime.NoteView(object->GetWorldPosition() - origin);
				}
			}
		}

		bool Covers(const Terrain& terrain, const TerrainImpl::TerrainRuntime* runtime, const Vec3& worldPosition) {
			const Vec3 local = worldPosition - OriginOf(terrain);
			if (const TerrainImpl::PageStore* store = StoreOf(runtime)) {
				const f32 size = store->GetPageSize(0);
				return store->Exists(TerrainImpl::PageKey{TerrainImpl::PageCoordOf(local.x, size), TerrainImpl::PageCoordOf(local.z, size), 0});
			}
			const TerrainAsset* asset = terrain.GetAsset().Get();
			const f32 tileSize = asset ? static_cast<f32>(TerrainImpl::PAGE_CELLS * asset->tilePages) * asset->spacing : 0.0f;
			Guid tile;
			return tileSize > 0.0f && asset->FindTile(TerrainImpl::PageCoordOf(local.x, tileSize), TerrainImpl::PageCoordOf(local.z, tileSize), tile);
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
		DropRuntime(false);
		DropDetails();
	}

	void Terrain::SetAsset(const Handle<TerrainAsset>& asset) {
		const bool changed = asset.Get() != _asset.Get();
		_asset = asset;
		if (changed) {
			DropRuntime(true);
		}
	}

	void Terrain::SetPixelError(f32 pixels) {
		if (std::isfinite(pixels)) {
			_pixelError = Math::Clamp(pixels, 1.0f, 32.0f);
		}
	}

	void Terrain::SetFullResolutionDistance(f32 meters) {
		if (std::isfinite(meters)) {
			_fullResolutionDistance = Math::Clamp(meters, 16.0f, 16384.0f);
		}
	}

	void Terrain::SetLayerDistance(f32 meters) {
		if (std::isfinite(meters)) {
			_layerDistance = Math::Clamp(meters, 0.0f, 16384.0f);
		}
	}

	void Terrain::SetHeightTransition(f32 transition) {
		if (std::isfinite(transition)) {
			_heightTransition = Math::Clamp(transition, 0.0f, 1.0f);
		}
	}

	void Terrain::OnEnable() {
		ProceduralRenderer::OnEnable();
		TerrainImpl::AddTerrain(this);
	}

	void Terrain::OnDisable() {
		TerrainImpl::RemoveTerrain(this);
		DropRuntime(true);
		ProceduralRenderer::OnDisable();
	}

	void Terrain::DropRuntime(bool publish) {
		TerrainImpl::TerrainRuntime* runtime = _runtime;
		_runtime = nullptr;
		_triedAsset = nullptr;
		_triedRevision = 0;
		_startPending = false;
		if (!runtime) {
			return;
		}
		PendingRegions pending;
		if (publish && runtime->IsInitialized()) {
			TerrainImpl::PageStore& store = runtime->GetStore();
			TakeRegionChanges(store, pending);
			Vector<TerrainImpl::PageKey> resident{GetMemoryResource(MemTag::Scene)};
			store.GetResidentKeys(resident);
			for (const TerrainImpl::PageKey& key : resident) {
				const TerrainImpl::PageData* page = key.level == 0 ? store.FindResident(key) : nullptr;
				if (page) {
					pending.changes.push_back(TerrainImpl::RegionChange{key, page->nodes[0].lowest, page->nodes[0].highest, false});
				}
			}
		}
		Delete(runtime);
		PublishRegions(*this, pending);
	}

	void Terrain::TickStore(f32 deltaSeconds) {
		SLT_PROFILE_ZONE("Terrain.Tick");
		const TerrainAsset* asset = _asset.Get();
		if (!asset) {
			if (_runtime || _triedAsset) {
				DropRuntime(true);
			}
			return;
		}
		const TerrainImpl::StoreSettings settings =
			MakeStoreSettings(TerrainImpl::ScaledFullDistance(_fullResolutionDistance, ProfileLODBias(), asset->spacing));
		const u64 layout = TerrainImpl::TerrainAssetAccess::GetLayoutRevision(*asset);
		if (_runtime && layout != _layoutRevision) {
			DropRuntime(true);
		}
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
			_layoutRevision = layout;
			_runtime->SetCollisionDistance(_collisionDistance);
			_startPending = true;
		} else if (!SameLiveSettings(_runtime->GetStore().GetSettings(), settings)) {
			_runtime->GetStore().SetSettings(settings);
		}
		if (!_runtime->Initialize(_draw)) {
			return;
		}
		if (_startPending) {
			_startPending = false;
			if (_loadOnStart) {
				LoadAroundViewers();
			}
		}
		AddTerrainViewers(*_runtime, OriginOf(*this), _collisionDistance);
		_runtime->Tick(deltaSeconds, _draw);
		TickDetails();
		TickTrees();
		PublishRegionChanges();
	}

	void Terrain::LoadAroundViewers() {
		const Vec3 origin = OriginOf(*this);
		AddTerrainViewers(*_runtime, origin, _collisionDistance);
		if (_draw) {
			NoteCameras(*_runtime, origin);
		}
		_runtime->Finish(std::numeric_limits<f64>::infinity(), _draw);
		FinishDetails(std::numeric_limits<f64>::infinity());
		FinishTrees(std::numeric_limits<f64>::infinity());
	}

	void Terrain::PublishRegionChanges() {
		TerrainImpl::PageStore& store = _runtime->GetStore();
		if (store.GetRegionChanges().empty()) {
			return;
		}
		PendingRegions pending;
		TakeRegionChanges(store, pending);
		PublishRegions(*this, pending);
	}

	bool Terrain::Sample(const Vec3& worldPosition, TerrainSample& out) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		if (!store || !Finite(worldPosition)) {
			return false;
		}
		const Vec3 origin = OriginOf(*this);
		if (!TerrainImpl::SampleAt(*store, worldPosition - origin, out)) {
			return false;
		}
		out.height += origin.y;
		return true;
	}

	bool Terrain::SampleHeight(const Vec3& worldPosition, f32& outHeight) const {
		TerrainSample sample;
		if (!Sample(worldPosition, sample) || sample.hole) {
			return false;
		}
		outHeight = sample.height;
		return true;
	}

	bool Terrain::SampleLayer(const Vec3& worldPosition, Handle<TerrainLayer>& outLayer) const {
		TerrainSample sample;
		const TerrainAsset* asset = _asset.Get();
		if (!asset || !Sample(worldPosition, sample) || sample.hole || sample.level != 0 || sample.layer >= asset->layers.size()) {
			return false;
		}
		outLayer = asset->layers[sample.layer];
		return true;
	}

	bool Terrain::Raycast(const Ray& ray, f32 maxDistance, TerrainHit& out) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		const f32 length = ray.direction.Length();
		if (!store || !Finite(ray.origin) || !Finite(ray.direction) || !(length > 0.0f) || std::isnan(maxDistance)) {
			return false;
		}
		const Vec3 origin = OriginOf(*this);
		Ray local;
		local.origin = ray.origin - origin;
		local.direction = ray.direction / length;
		if (!TerrainImpl::RaycastPages(*store, local, maxDistance, out)) {
			return false;
		}
		out.point += origin;
		return true;
	}

	bool Terrain::IsRegionLoaded(const Vec3& center, f32 radius) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		if (!store || !Finite(center) || !std::isfinite(radius)) {
			return false;
		}
		const Vec3 local = center - OriginOf(*this);
		return store->IsRegionResident(local.x, local.z, std::max(radius, 0.0f));
	}

	bool Terrain::LoadRegion(const Vec3& center, f32 radius, f32 timeoutSeconds) {
		if (!IsEffectivelyEnabled() || !Finite(center) || !std::isfinite(radius) || std::isnan(timeoutSeconds)) {
			return false;
		}
		if (!StoreOf(_runtime)) {
			TickStore(0.0f);
		}
		if (!StoreOf(_runtime)) {
			return false;
		}
		const Vec3 origin = OriginOf(*this);
		const Vec3 local = center - origin;
		AddTerrainViewers(*_runtime, origin, _collisionDistance);
		const TerrainImpl::StoreRegion region{local.x, local.z, std::max(radius, 0.0f), REGION_HOLD_SECONDS};
		const bool loaded = _runtime->LoadRegion(region, std::max(static_cast<f64>(timeoutSeconds), 0.0), _draw);
		PublishRegionChanges();
		return loaded;
	}

	AABB Terrain::GetWorldBounds() const {
		AABB bounds;
		if (!StoreOf(_runtime) || !_runtime->GetBounds(bounds)) {
			return AABB::Empty();
		}
		const Vec3 origin = OriginOf(*this);
		return AABB(bounds.min + origin, bounds.max + origin);
	}

	u32 Terrain::GetResidentPageCount() const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		return store ? store->GetCounters().resident : 0;
	}

	u32 Terrain::GetWantedPageCount() const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		return store ? store->GetCounters().wanted : 0;
	}

	void Terrain::SetCollisionDistance(f32 meters) {
		if (!std::isfinite(meters)) {
			return;
		}
		_collisionDistance = Math::Clamp(meters, 0.0f, 16384.0f);
		if (_runtime) {
			_runtime->SetCollisionDistance(_collisionDistance);
		}
	}

	u32 Terrain::GetCollisionPageCount() const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		return store ? static_cast<u32>(store->GetCollisionKeys().size()) : 0;
	}

	bool Terrain::GetCollisionPage(u32 index, TerrainPageCoord& out) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		if (!store || index >= store->GetCollisionKeys().size()) {
			return false;
		}
		const TerrainImpl::PageKey key = store->GetCollisionKeys()[index];
		out = TerrainPageCoord{key.x, key.z};
		return true;
	}

	f32 Terrain::GetPageSize() const {
		const TerrainAsset* asset = _asset.Get();
		return asset ? static_cast<f32>(TERRAIN_PAGE_CELLS) * asset->spacing : 0.0f;
	}

	bool Terrain::IsPageLoaded(i32 pageX, i32 pageZ) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		return store && store->FindResident(TerrainImpl::PageKey{pageX, pageZ, 0});
	}

	bool Terrain::CopyPage(i32 pageX, i32 pageZ, std::span<u16> heights, std::span<u8> surface) const {
		const TerrainImpl::PageStore* store = StoreOf(_runtime);
		const TerrainImpl::PageData* page = store ? store->FindResident(TerrainImpl::PageKey{pageX, pageZ, 0}) : nullptr;
		return page && CopyOut(*page, heights, surface);
	}

	bool Terrain::ReadPage(i32 pageX, i32 pageZ, std::span<u16> heights, std::span<u8> surface) {
		if (CopyPage(pageX, pageZ, heights, surface)) {
			return true;
		}
		if (!IsEffectivelyEnabled()) {
			return false;
		}
		if (!StoreOf(_runtime)) {
			TickStore(0.0f);
		}
		if (!StoreOf(_runtime)) {
			return false;
		}
		TerrainImpl::PageData page;
		return _runtime->ReadPage(TerrainImpl::PageKey{pageX, pageZ, 0}, page) && CopyOut(page, heights, surface);
	}

	u32 Terrain::GetEnabledCount() {
		return static_cast<u32>(TerrainImpl::GetEnabledTerrains().size());
	}

	Terrain* Terrain::GetEnabled(u32 index) {
		const std::span<Terrain* const> terrains = TerrainImpl::GetEnabledTerrains();
		return index < terrains.size() ? terrains[index] : nullptr;
	}

	Terrain* Terrain::FindAt(const Vec3& worldPosition) {
		if (!Finite(worldPosition)) {
			return nullptr;
		}
		for (Terrain* terrain : TerrainImpl::GetEnabledTerrains()) {
			if (Covers(*terrain, terrain->_runtime, worldPosition)) {
				return terrain;
			}
		}
		return nullptr;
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
		plan.HideObjectsBehind(HashGround());
		plan.Read(runtime->GetPools()->GetHeights(), RHI::ResourceState::ShaderResource);
		DeclareDetails(plan, bounds);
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
		if (RecordDetails(context)) {
			return;
		}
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
		runtime->NoteView(view.viewpoint, lod.scale / static_cast<f32>(Math::Max(context.GetExtent().y, 1)), lod.perspective);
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

	u64 Terrain::HashGround() const {
		const TerrainImpl::TerrainPools* pools = _runtime ? _runtime->GetPools() : nullptr;
		if (!pools) {
			return 0;
		}
		const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
		const Vec3 origin = OriginOf(*this);
		const f32 inputs[] = {origin.x,
							  origin.y,
							  origin.z,
							  _pixelError,
							  _fullResolutionDistance,
							  profile ? profile->lodBias : 1.0f,
							  profile ? static_cast<f32>(profile->maximumLODLevel) : 0.0f};
		return PakContentHash(inputs, sizeof(inputs), pools->HashGround()) | 1u;
	}

	u64 Terrain::GetCasterRevision(const ProceduralLODView& lod, f32 texelMeters) {
		const u64 ground = CastsDetails() ? 0 : HashGround();
		if (ground == 0) {
			return 0;
		}
		Vec3 viewpoint = lod.origin;
		// slides should move ground by under 1/4 texel in a step
		if (const f32 step = texelMeters * lod.scale / (16.0f * Math::Clamp(_pixelError, 1.0f, 32.0f)); step > 0.0f) {
			viewpoint = Vec3(std::round(viewpoint.x / step), std::round(viewpoint.y / step), std::round(viewpoint.z / step)) * step;
		}
		const f32 inputs[] = {viewpoint.x,
							  viewpoint.y,
							  viewpoint.z,
							  lod.scale,
							  lod.perspective ? 1.0f : 0.0f};
		return PakContentHash(inputs, sizeof(inputs), ground) | 1u;
	}

	namespace TerrainImpl {

		void TerrainAccess::Tick(Terrain& terrain, f32 deltaSeconds) {
			terrain.TickStore(deltaSeconds);
		}

		void TerrainAccess::Start(Terrain& terrain) {
			if (!terrain._runtime || terrain._startPending) {
				terrain.TickStore(0.0f);
			}
		}

		bool TerrainAccess::FinishDetails(Terrain& terrain, f64 timeoutSeconds) {
			return terrain.FinishDetails(timeoutSeconds);
		}

		bool TerrainAccess::FinishTrees(Terrain& terrain, f64 timeoutSeconds) {
			return terrain.FinishTrees(timeoutSeconds);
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

		void TerrainAccess::SetHeldLayer(Terrain& terrain, u8 layer) {
			if (terrain._runtime) {
				terrain._runtime->SetHeldLayer(layer);
			}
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
