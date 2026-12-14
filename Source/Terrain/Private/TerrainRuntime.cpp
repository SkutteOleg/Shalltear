#include "TerrainRuntime.h"

#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"

#include "Assets/TileAssetAccess.h"
#include "Draw/Pools.h"
#include "Sources/CookedSource.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainImpl {

	namespace {

		struct FactoryEntry {
			SourceFactory factory = nullptr;
			void* user = nullptr;
			const void* owner = nullptr;
		};

		struct FactoryList {
			Vector<FactoryEntry> entries{GetMemoryResource(MemTag::Scene)};
		};

		FactoryList* _factories = nullptr;
		u64 _factoryRevision = 1;

		// 1 cm apart = same view
		constexpr f32 SAME_VIEW_SQUARED = 1e-4f;

		bool SameView(const SelectionView& a, const SelectionView& b) {
			if (a.viewpoint != b.viewpoint || a.scale != b.scale || a.perspective != b.perspective || a.pixelError != b.pixelError ||
				a.fullDistance != b.fullDistance || a.finestLevel != b.finestLevel || a.planeCount != b.planeCount) {
				return false;
			}
			for (u32 at = 0; at < a.planeCount; ++at) {
				if (a.planes[at].normal != b.planes[at].normal || a.planes[at].distance != b.planes[at].distance) {
					return false;
				}
			}
			return true;
		}

	} // anonymous namespace

	void RegisterSourceFactory(SourceFactory factory, void* user, const void* owner) {
		if (!factory) {
			return;
		}
		if (!_factories) {
			_factories = New<FactoryList>(MemTag::Scene);
		}
		_factories->entries.push_back(FactoryEntry{factory, user, owner});
		++_factoryRevision;
	}

	u32 UnregisterSourceFactoriesOwnedBy(const void* owner) {
		if (!_factories) {
			return 0;
		}
		Vector<FactoryEntry>& entries = _factories->entries;
		const size_t before = entries.size();
		entries.erase(std::remove_if(entries.begin(), entries.end(), [owner](const FactoryEntry& entry) { return entry.owner == owner; }),
					  entries.end());
		const u32 removed = static_cast<u32>(before - entries.size());
		_factoryRevision += removed > 0 ? 1 : 0;
		if (entries.empty()) {
			Delete(_factories);
			_factories = nullptr;
		}
		return removed;
	}

	IPageSource* CreateSource(const TerrainAsset& asset) {
		if (std::shared_ptr<const CookedTerrain> cooked = TerrainAssetAccess::GetCooked(asset)) {
			return New<CookedSource>(MemTag::Scene, asset, std::move(cooked));
		}
		if (!_factories) {
			return nullptr;
		}
		for (size_t at = _factories->entries.size(); at-- > 0;) {
			const FactoryEntry& entry = _factories->entries[at];
			if (IPageSource* source = entry.factory(asset, entry.user)) {
				return source;
			}
		}
		return nullptr;
	}

	void ReleaseSourceFactories() {
		if (_factories) {
			Delete(_factories);
			_factories = nullptr;
			++_factoryRevision;
		}
	}

	u64 GetSourceFactoryRevision() {
		return _factoryRevision;
	}

	TerrainRuntime::OwnedSource::~OwnedSource() {
		Delete(source);
	}

	TerrainRuntime::TerrainRuntime(IPageSource* source, const StoreSettings& settings) : _source{source}, _store(*source, settings) {
		_viewers.reserve(MAX_NOTED_VIEWS * 2);
		_lastViewers.reserve(MAX_NOTED_VIEWS * 2);
		_treeViews.reserve(MAX_NOTED_VIEWS * 3);
		_details = New<DetailField>(MemTag::Scene, *source, _store);
		_trees = New<TreeField>(MemTag::Scene, *source);
		for (CachedSelection& cached : _cache) {
			cached.patches.reserve(512);
		}
	}

	TerrainRuntime::~TerrainRuntime() {
		Delete(_trees);
		_trees = nullptr;
		Delete(_details);
		_details = nullptr;
		_store.SetSink(nullptr);
		if (_pools) {
			Delete(_pools);
			_pools = nullptr;
		}
	}

	void TerrainRuntime::MakePools() {
		if (_pools || !RenderSystem::GetDevice() || _store.GetSlotCapacity() == 0) {
			return;
		}
		TerrainPools* pools = New<TerrainPools>(MemTag::Graphics, _store);
		if (!pools->Create(_store.GetSlotCapacity())) {
			Delete(pools);
			return;
		}
		_pools = pools;
		_store.SetSink(_pools);
	}

	bool TerrainRuntime::Initialize(bool drawing) {
		if (_initialized) {
			return true;
		}
		if (!_source.source->IsReady()) {
			return false;
		}
		if (drawing) {
			MakePools();
		}
		_source.source->WantTextures(_pools != nullptr);
		_initialized = _store.Initialize();
		return _initialized;
	}

	bool TerrainRuntime::BeginFrame(std::span<const Handle<TerrainLayer>> layers) {
		_cacheCount = 0;
		_cacheNext = 0;
		_pageTable = 0;
		if (!_initialized) {
			return false;
		}
		if (!_pools) {
			MakePools();
			if (!_pools) {
				return false;
			}
			_pools->UploadResident();
			_source.source->WantTextures(true);
			_store.RequestTextures();
		}
		_pools->UpdateLayers(layers, _heldLayer);
		_pageTable = _pools->WritePageTable();
		return _pageTable != 0 && _store.GetCounters().resident > 0;
	}

	bool TerrainRuntime::GetBounds(AABB& out) const {
		const u32 top = _store.GetTopLevel();
		i32 firstX = 0;
		i32 firstZ = 0;
		i32 lastX = 0;
		i32 lastZ = 0;
		if (!_store.GetPageRange(top, firstX, firstZ, lastX, lastZ)) {
			return false;
		}
		const TerrainGrid& grid = _store.GetGrid();
		const f32 size = _store.GetPageSize(top);
		bool any = false;
		for (i32 z = firstZ; z <= lastZ; ++z) {
			for (i32 x = firstX; x <= lastX; ++x) {
				const PageData* page = _store.FindResident(PageKey{x, z, static_cast<u8>(top)});
				if (!page || page->nodes[0].IsEmpty()) {
					continue;
				}
				const Vec3 low(static_cast<f32>(x) * size, grid.heightBase + static_cast<f32>(page->nodes[0].lowest) * grid.heightStep,
							   static_cast<f32>(z) * size);
				const Vec3 high(low.x + size, grid.heightBase + static_cast<f32>(page->nodes[0].highest) * grid.heightStep, low.z + size);
				if (!any) {
					out = AABB(low, high);
					any = true;
				} else {
					out.Encapsulate(low);
					out.Encapsulate(high);
				}
			}
		}
		return any;
	}

	f32 ScaledFullDistance(f32 fullDistance, f32 lodBias, f32 spacing) {
		return std::max(fullDistance * Math::Clamp(lodBias, 0.01f, 100.0f), MIN_RING_CELLS * spacing);
	}

	SelectionView MakeSelectionView(const ProceduralLODView& lod, const Vec3& origin, f32 fullDistance, f32 pixelError, f32 lodBias,
									i32 maximumLevel, f32 spacing) {
		SelectionView view;
		view.viewpoint = lod.origin - origin;
		view.scale = lod.scale;
		view.perspective = lod.perspective;
		view.pixelError = pixelError;
		view.fullDistance = ScaledFullDistance(fullDistance, lodBias, spacing);
		view.finestLevel = static_cast<u32>(Math::Clamp(maximumLevel, 0, 7));
		return view;
	}

	std::span<const SelectedPatch> TerrainRuntime::Select(const SelectionView& view) {
		for (u32 at = 0; at < _cacheCount; ++at) {
			if (SameView(_cache[at].view, view)) {
				return _cache[at].patches;
			}
		}
		CachedSelection& cached = _cache[_cacheNext];
		_cacheNext = (_cacheNext + 1) % MAX_CACHED_SELECTIONS;
		_cacheCount = _cacheCount < MAX_CACHED_SELECTIONS ? _cacheCount + 1 : _cacheCount;
		cached.view = view;
		SLT_PROFILE_ZONE("Terrain.Select");
		_selector.Select(_store, view);
		const std::span<const SelectedPatch> patches = _selector.GetPatches();
		cached.patches.assign(patches.begin(), patches.end());
		return cached.patches;
	}

	void TerrainRuntime::RestoreDevice() {
		_details->RestoreDevice();
		if (_pools) {
			_pools->Restore();
			_store.RequestTextures();
		}
	}

	void TerrainRuntime::TickDetails(std::span<const DetailRule> rules, const DetailSettings& settings, bool drawing) {
		RHI::Device* device = drawing ? RenderSystem::GetDevice() : nullptr;
		DetailSettings live = settings;
		live.draw = settings.draw && device && _initialized;
		_details->Tick(GetDrawnViews(), rules, live, device);
	}

	bool TerrainRuntime::FinishDetails(std::span<const DetailRule> rules, const DetailSettings& settings, f64 timeoutSeconds, bool drawing) {
		RHI::Device* device = drawing ? RenderSystem::GetDevice() : nullptr;
		DetailSettings live = settings;
		live.draw = settings.draw && device && _initialized;
		return _details->Finish(GetDrawnViews(), rules, live, device, timeoutSeconds);
	}

	void TerrainRuntime::NoteView(const Vec3& origin, f32 lodScale, bool perspective) {
		for (u32 at = 0; at < _notedCount; ++at) {
			const Vec3 delta = _noted[at] - origin;
			if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z < SAME_VIEW_SQUARED) {
				return;
			}
		}
		if (_notedCount < MAX_NOTED_VIEWS) {
			_notedLOD[_notedCount] = TreeView{origin, lodScale, perspective};
			_noted[_notedCount++] = origin;
		}
	}

	void TerrainRuntime::GatherViewers(bool drawing) {
		if (!drawing) {
			_keptCount = 0;
		} else if (_notedCount > 0) {
			std::copy(_noted, _noted + _notedCount, _kept);
			std::copy(_notedLOD, _notedLOD + _notedCount, _keptLOD);
			_keptCount = _notedCount;
		}
		for (u32 at = 0; at < _keptCount; ++at) {
			_viewers.push_back(StoreViewer{_kept[at], 1.0f, _collisionDistance, true});
		}
		_notedCount = 0;
	}

	void TerrainRuntime::Tick(f32 deltaSeconds, bool drawing) {
		GatherViewers(drawing);
		_store.Tick(_viewers, deltaSeconds);
		_lastViewers.clear();
		for (const StoreViewer& viewer : _viewers) {
			_lastViewers.push_back(viewer.position);
		}
		_viewers.clear();
	}

	void TerrainRuntime::GatherTreeViews() {
		_treeViews.assign(_keptLOD, _keptLOD + _keptCount);
		for (const Vec3& position : _lastViewers) {
			_treeViews.push_back(TreeView{position, DEFAULT_TREE_LOD_SCALE, true});
		}
	}

	void TerrainRuntime::TickTrees(std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings) {
		GatherTreeViews();
		_trees->Tick(_treeViews, kinds, owner, settings);
	}

	bool TerrainRuntime::FinishTrees(std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings, f64 timeoutSeconds) {
		GatherTreeViews();
		return _trees->Finish(_treeViews, kinds, owner, settings, timeoutSeconds);
	}

	bool TerrainRuntime::Finish(f64 timeoutSeconds, bool drawing) {
		GatherViewers(drawing);
		const bool finished = _store.Finish(_viewers, timeoutSeconds);
		_lastViewers.clear();
		for (const StoreViewer& viewer : _viewers) {
			_lastViewers.push_back(viewer.position);
		}
		_viewers.clear();
		return finished;
	}

	bool TerrainRuntime::ReadPage(PageKey key, PageData& out) {
		IPageSource* source = _source.source;
		if (!_initialized || !source || !source->IsReady() || !_store.Exists(key)) {
			return false;
		}
		source->Prepare(key);
		return source->Read(key, out);
	}

	bool TerrainRuntime::LoadRegion(const StoreRegion& region, f64 timeoutSeconds, bool drawing) {
		GatherViewers(drawing);
		const bool loaded = _store.LoadRegion(_viewers, region, timeoutSeconds);
		_viewers.clear();
		return loaded;
	}

} // namespace Shalltear::TerrainImpl
