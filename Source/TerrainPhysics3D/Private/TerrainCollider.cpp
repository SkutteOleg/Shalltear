#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"

#include "TerrainColliders.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace Shalltear {

	namespace TerrainPhysics3DImpl {

		namespace {

			// in fixed steps
			constexpr u64 HOLD_TICKS = 120;
			constexpr size_t PAGE_HEIGHTS = static_cast<size_t>(TERRAIN_PAGE_SAMPLES) * TERRAIN_PAGE_SAMPLES;
			constexpr size_t PAGE_CELLS = static_cast<size_t>(TERRAIN_PAGE_CELLS) * TERRAIN_PAGE_CELLS;

			struct ColliderList {
				Vector<TerrainCollider*> colliders{GetMemoryResource(MemTag::Physics)};
				Vector<u16> heights{GetMemoryResource(MemTag::Physics)};
				Vector<u8> surface{GetMemoryResource(MemTag::Physics)};
			};

			ColliderList* _list = nullptr;

			ColliderList& List() {
				if (!_list) {
					_list = New<ColliderList>(MemTag::Physics);
					_list->heights.resize(PAGE_HEIGHTS);
					_list->surface.resize(PAGE_CELLS);
				}
				return *_list;
			}

			std::span<u16> Heights() {
				return std::span<u16>(List().heights.data(), PAGE_HEIGHTS);
			}

			std::span<u8> Surface() {
				return std::span<u8>(List().surface.data(), PAGE_CELLS);
			}

			bool Before(TerrainPageCoord a, TerrainPageCoord b) {
				return a.z != b.z ? a.z < b.z : a.x < b.x;
			}

			bool Same(TerrainPageCoord a, TerrainPageCoord b) {
				return a.x == b.x && a.z == b.z;
			}

			HeightFieldLayout PageLayout(const TerrainAsset& asset, TerrainPageCoord page) {
				const f32 size = static_cast<f32>(TERRAIN_PAGE_CELLS) * asset.spacing;
				HeightFieldLayout layout;
				layout.position = Vec3{static_cast<f32>(page.x) * size, 0.0f, static_cast<f32>(page.z) * size};
				layout.samplesX = TERRAIN_PAGE_SAMPLES;
				layout.samplesZ = TERRAIN_PAGE_SAMPLES;
				layout.spacing = asset.spacing;
				layout.heightBase = asset.heightBase;
				layout.heightStep = asset.heightStep;
				return layout;
			}

		} // anonymous namespace

		void AddCollider(TerrainCollider* collider) {
			Vector<TerrainCollider*>& colliders = List().colliders;
			if (std::find(colliders.begin(), colliders.end(), collider) == colliders.end()) {
				colliders.push_back(collider);
			}
		}

		void RemoveCollider(TerrainCollider* collider) {
			if (!_list) {
				return;
			}
			Vector<TerrainCollider*>& colliders = _list->colliders;
			colliders.erase(std::remove(colliders.begin(), colliders.end(), collider), colliders.end());
			if (colliders.empty()) {
				ReleaseColliders();
			}
		}

		void UpdateColliders() {
			for (size_t at = 0; _list && at < _list->colliders.size(); ++at) {
				ColliderAccess::Update(*_list->colliders[at]);
			}
		}

		void RefreshChangedPage(const TerrainRegionEvent& event) {
			const Terrain* changed = event.terrain.Get();
			for (size_t at = 0; changed && _list && at < _list->colliders.size(); ++at) {
				TerrainCollider& collider = *_list->colliders[at];
				Terrain* terrain = ColliderAccess::FindTerrain(collider);
				const SceneObject* owner = terrain ? terrain->GetOwner().Get() : nullptr;
				const f32 size = terrain ? terrain->GetPageSize() : 0.0f;
				if (terrain != changed || !owner || !(size > 0.0f)) {
					continue;
				}
				const Vec3 local = event.bounds.Center() - owner->GetWorldPosition();
				const TerrainPageCoord page{static_cast<i32>(std::floor(local.x / size)), static_cast<i32>(std::floor(local.z / size))};
				collider.RefreshPages({&page, 1});
			}
		}

		void ReleaseColliders() {
			Delete(_list);
			_list = nullptr;
		}

	} // namespace TerrainPhysics3DImpl

	TerrainCollider::~TerrainCollider() {
		DropTrees();
	}

	void TerrainCollider::SetLayerMaterials(std::span<const Handle<PhysicsMaterial>> materials) {
		_layerMaterials.assign(materials.begin(), materials.end());
		SetCellMaterials(_layerMaterials);
	}

	void TerrainCollider::SetMode(TerrainCollisionMode mode) {
		_mode = mode;
	}

	void TerrainCollider::SetCollisionDistance(f32 meters) {
		if (std::isfinite(meters)) {
			_collisionDistance = Math::Clamp(meters, 16.0f, 4096.0f);
		}
	}

	void TerrainCollider::OnEnable() {
		HeightFieldCollider::OnEnable();
		TerrainPhysics3DImpl::AddCollider(this);
		Terrain* terrain = FindTerrain();
		if (terrain && _mode == TerrainCollisionMode::AroundViewers) {
			terrain->SetCollisionDistance(_collisionDistance);
		}
	}

	void TerrainCollider::OnDisable() {
		TerrainPhysics3DImpl::RemoveCollider(this);
		DropFields();
		DropTrees();
		if (Terrain* terrain = FindTerrain()) {
			terrain->SetCollisionDistance(0.0f);
			if (_allTrees) {
				terrain->SetLoadAllTrees(false);
			}
		}
		_allTrees = false;
		HeightFieldCollider::OnDisable();
	}

	Terrain* TerrainCollider::FindTerrain() const {
		const SceneObject* owner = GetOwner().Get();
		return owner ? owner->GetComponent<Terrain>().Get() : nullptr;
	}

	TerrainCollider::PageField* TerrainCollider::FindPage(TerrainPageCoord page) {
		auto found = std::lower_bound(_pages.begin(), _pages.end(), page,
									  [](const PageField& entry, TerrainPageCoord key) { return TerrainPhysics3DImpl::Before(entry.page, key); });
		return found != _pages.end() && TerrainPhysics3DImpl::Same(found->page, page) ? &*found : nullptr;
	}

	const TerrainCollider::PageField* TerrainCollider::FindPage(TerrainPageCoord page) const {
		return const_cast<TerrainCollider*>(this)->FindPage(page);
	}

	void TerrainCollider::AddPage(const TerrainAsset& asset, TerrainPageCoord page) {
		const u32 field = AddField(TerrainPhysics3DImpl::PageLayout(asset, page), TerrainPhysics3DImpl::Heights(), TerrainPhysics3DImpl::Surface());
		if (field == 0) {
			return;
		}
		auto at = std::lower_bound(_pages.begin(), _pages.end(), page,
								   [](const PageField& entry, TerrainPageCoord key) { return TerrainPhysics3DImpl::Before(entry.page, key); });
		_pages.insert(at, PageField{page, field, _ticks});
		_pagesMoved = true;
	}

	void TerrainCollider::ReadEverything(Terrain& terrain, const TerrainAsset& asset) {
		bool complete = true;
		const i32 side = static_cast<i32>(asset.tilePages);
		const u32 tiles = asset.GetTileCount();
		for (u32 index = 0; index < tiles; ++index) {
			TerrainTileRef tile;
			if (!asset.GetTile(index, tile)) {
				continue;
			}
			for (i32 z = tile.z * side; z < (tile.z + 1) * side; ++z) {
				for (i32 x = tile.x * side; x < (tile.x + 1) * side; ++x) {
					const TerrainPageCoord page{x, z};
					if (FindPage(page)) {
						continue;
					}
					if (terrain.ReadPage(x, z, TerrainPhysics3DImpl::Heights(), TerrainPhysics3DImpl::Surface())) {
						AddPage(asset, page);
					} else {
						complete = false;
					}
				}
			}
		}
		_complete = complete;
	}

	void TerrainCollider::Update() {
		Terrain* terrain = FindTerrain();
		if (!terrain || !terrain->IsEffectivelyEnabled()) {
			if (!terrain && !_warned) {
				const SceneObject* owner = GetOwner().Get();
				SLT_LOG_WARN("Physics", "'{}' has a TerrainCollider without a Terrain. Add a Terrain", owner ? owner->name : str("<destroyed>"));
				_warned = true;
			}
			DropFields();
			DropTrees();
			return;
		}
		_warned = false;

		const TerrainAsset* asset = terrain->GetAsset().Get();
		if (asset != _builtAsset || _mode != _builtMode) {
			DropFields();
			DropTrees();
			_builtAsset = asset;
			_builtMode = _mode;
		}
		if (GetCellMaterials() != _layerMaterials) {
			SetCellMaterials(_layerMaterials);
		}
		if (!asset) {
			return;
		}
		++_ticks;

		if (_mode == TerrainCollisionMode::Everything) {
			if (terrain->GetCollisionDistance() != 0.0f) {
				terrain->SetCollisionDistance(0.0f);
			}
			if (!terrain->GetLoadAllTrees()) {
				terrain->SetLoadAllTrees(true);
				_allTrees = true;
			}
			if (!_complete) {
				ReadEverything(*terrain, *asset);
			}
			UpdateTrees(*terrain, *asset);
			return;
		}

		if (_allTrees) {
			terrain->SetLoadAllTrees(false);
			_allTrees = false;
		}
		if (terrain->GetCollisionDistance() != _collisionDistance) {
			terrain->SetCollisionDistance(_collisionDistance);
		}
		const u32 count = terrain->GetCollisionPageCount();
		for (u32 index = 0; index < count; ++index) {
			TerrainPageCoord page;
			if (!terrain->GetCollisionPage(index, page)) {
				continue;
			}
			if (PageField* known = FindPage(page)) {
				known->seen = _ticks;
				continue;
			}
			if (terrain->CopyPage(page.x, page.z, TerrainPhysics3DImpl::Heights(), TerrainPhysics3DImpl::Surface())) {
				AddPage(*asset, page);
			}
		}
		std::erase_if(_pages, [this](const PageField& entry) {
			if (_ticks - entry.seen <= TerrainPhysics3DImpl::HOLD_TICKS) {
				return false;
			}
			RemoveField(entry.field);
			_pagesMoved = true;
			return true;
		});
		UpdateTrees(*terrain, *asset);
	}

	namespace {

		bool HasPrototypeColliders(Handle<SceneObject> node) {
			const SceneObject* live = node.Get();
			if (!live) {
				return false;
			}
			if (live->GetComponent<Collider>().IsValid()) {
				return true;
			}
			for (u32 child = 0; child < live->GetChildCount(); ++child) {
				if (HasPrototypeColliders(live->GetChild(child))) {
					return true;
				}
			}
			return false;
		}

	} // anonymous namespace

	void TerrainCollider::DropTrees() {
		for (const auto& [id, entry] : _treeShapes) {
			RemovePrototypeShapes(entry.first);
		}
		_treeShapes.clear();
		for (const Handle<SceneObject>& prototype : _treePrototypes) {
			if (prototype.IsValid()) {
				SceneSystem::DestroyDetached(prototype);
			}
		}
		_treePrototypes.clear();
		_treePrefabs.clear();
		_treeRevision = 0;
	}

	void TerrainCollider::UpdateTrees(Terrain& terrain, const TerrainAsset& asset) {
		if (!_treeColliders || asset.trees.empty()) {
			DropTrees();
			return;
		}
		bool same = asset.trees.size() == _treePrefabs.size();
		for (size_t at = 0; same && at < asset.trees.size(); ++at) {
			const PrefabAsset* prefab = asset.trees[at].prefab.Get();
			same = (prefab ? prefab->assetId : Guid{}) == _treePrefabs[at];
		}
		if (!same) {
			DropTrees();
			for (const TerrainTreeKind& kind : asset.trees) {
				const PrefabAsset* prefab = kind.prefab.Get();
				_treePrefabs.push_back(prefab ? prefab->assetId : Guid{});
				Handle<SceneObject> prototype = prefab ? SceneSystem::InstantiateDetached(prefab->assetId) : Handle<SceneObject>{};
				if (prototype.IsValid() && !HasPrototypeColliders(prototype)) {
					SceneSystem::DestroyDetached(prototype);
					prototype = {};
				}
				_treePrototypes.push_back(prototype);
			}
		}
		const u64 revision = terrain.GetTreeRevision();
		if (revision == _treeRevision && !_pagesMoved) {
			return;
		}
		_treeRevision = revision;
		_pagesMoved = false;
		++_treePass;
		const SceneObject* owner = GetOwner().Get();
		const Vec3 origin = owner ? owner->GetWorldPosition() : Vec3{};
		_found.clear();
		if (_mode == TerrainCollisionMode::Everything) {
			const AABB bounds = terrain.GetWorldBounds();
			if (bounds.IsValid()) {
				terrain.FindTrees(bounds.Center(), bounds.Size().Length(), _found);
			}
		} else {
			const f32 pageSize = terrain.GetPageSize();
			for (const PageField& entry : _pages) {
				const Vec3 center = origin + Vec3((static_cast<f32>(entry.page.x) + 0.5f) * pageSize, 0.0f, (static_cast<f32>(entry.page.z) + 0.5f) * pageSize);
				terrain.FindTrees(center, pageSize * 0.7072f, _near);
				_found.insert(_found.end(), _near.begin(), _near.end());
			}
		}
		for (const TerrainTree& tree : _found) {
			if (tree.kind >= _treePrototypes.size() || !_treePrototypes[tree.kind].IsValid()) {
				continue;
			}
			const auto known = _treeShapes.find(tree.id);
			if (known != _treeShapes.end()) {
				known->second.second = _treePass;
				continue;
			}
			const u32 shapes = AddPrototypeShapes(_treePrototypes[tree.kind], tree.position - origin, Quat::AngleAxis(tree.rotation, Vec3(0.0f, 1.0f, 0.0f)),
												  Vec3(tree.widthScale, tree.heightScale, tree.widthScale));
			if (shapes != 0) {
				_treeShapes[tree.id] = {shapes, _treePass};
			}
		}
		for (auto it = _treeShapes.begin(); it != _treeShapes.end();) {
			if (it->second.second == _treePass) {
				++it;
				continue;
			}
			RemovePrototypeShapes(it->second.first);
			it = _treeShapes.erase(it);
		}
	}

	void TerrainCollider::DropFields() {
		ClearFields();
		_pages.clear();
		_pagesMoved = true;
		_complete = false;
		_builtAsset = nullptr;
	}

	bool TerrainCollider::IsLoadedAt(const Vec3& worldPosition) const {
		const Terrain* terrain = FindTerrain();
		const SceneObject* owner = GetOwner().Get();
		const f32 size = terrain ? terrain->GetPageSize() : 0.0f;
		if (!owner || !(size > 0.0f) || !std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.z)) {
			return false;
		}
		const Vec3 local = worldPosition - owner->GetWorldPosition();
		const TerrainPageCoord page{static_cast<i32>(std::floor(local.x / size)), static_cast<i32>(std::floor(local.z / size))};
		return FindPage(page) != nullptr;
	}

	void TerrainCollider::RefreshPages(std::span<const TerrainPageCoord> pages) {
		Terrain* terrain = FindTerrain();
		const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
		if (!asset || asset != _builtAsset) {
			return;
		}
		for (const TerrainPageCoord& page : pages) {
			PageField* known = FindPage(page);
			if (known && terrain->ReadPage(page.x, page.z, TerrainPhysics3DImpl::Heights(), TerrainPhysics3DImpl::Surface())) {
				ReplaceField(known->field, TerrainPhysics3DImpl::PageLayout(*asset, page), TerrainPhysics3DImpl::Heights(), TerrainPhysics3DImpl::Surface());
			}
		}
	}

	void TerrainCollider::RefreshAll() {
		Vector<TerrainPageCoord> pages{GetMemoryResource(MemTag::Physics)};
		for (const PageField& entry : _pages) {
			pages.push_back(entry.page);
		}
		RefreshPages(pages);
	}

} // namespace Shalltear
