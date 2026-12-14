#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Shalltear/Terrain/TerrainViewer.h"

#include "TerrainRuntime.h"
#include "TerrainSettings.h"
#include "TerrainSystem.h"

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
		const TerrainAsset* asset = _asset.Get();
		if (!asset) {
			if (_runtime || _triedAsset) {
				DropRuntime();
			}
			return;
		}
		const TerrainImpl::StoreSettings settings = MakeStoreSettings(_fullResolutionDistance);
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
			_runtime->Initialize();
		} else if (!SameLiveSettings(_runtime->GetStore().GetSettings(), settings)) {
			_runtime->GetStore().SetSettings(settings);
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
		_runtime->Tick(deltaSeconds);
	}

	void Terrain::Declare(ProceduralPlan& plan) {
		(void)plan;
	}

	void Terrain::Record(ProceduralContext& context) {
		(void)context;
	}

	namespace TerrainImpl {

		void TerrainAccess::Tick(Terrain& terrain, f32 deltaSeconds) {
			terrain.TickStore(deltaSeconds);
		}

		TerrainRuntime* TerrainAccess::GetRuntime(Terrain& terrain) {
			return terrain._runtime;
		}

	} // namespace TerrainImpl

} // namespace Shalltear
