#include "Trees/TreeField.h"

#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Math/Quat.h"
#include "Shalltear/Core/Profiler.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "Store/PageStore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr u8 PHASE_IDLE = 0;
		constexpr u8 PHASE_RUNNING = 1;
		constexpr u8 PHASE_DONE = 2;
		constexpr i64 ID_BIAS = 1ll << 23;
		constexpr u64 ID_MASK = (1ull << 24) - 1;
		constexpr f32 ANGLE_STEP = 360.0f / 256.0f;

		i32 FloorDivide(i32 value, i32 divisor) {
			const i32 quotient = value / divisor;
			return quotient * divisor > value ? quotient - 1 : quotient;
		}

		u64 LevelsOf(const LODGroup* group, const SceneObject& node) {
			if (!group) {
				return ~0ull;
			}
			u64 levels = 0;
			for (u32 level = 0; level < group->GetLevelCount() && level < LODChoice::MAX_LEVELS; ++level) {
				for (const Handle<SceneObject>& object : group->GetLevel(level).objects) {
					levels |= object.Get() == &node ? 1ull << level : 0ull;
				}
			}
			return levels == 0 ? ~0ull : levels;
		}

		void CollectParts(TreePrototype& prototype, SceneObject& node, const Mat4& rootInverse, AABB& bounds) {
			Vector<Handle<MeshRenderer>> renderers{GetMemoryResource(MemTag::Scene)};
			node.GetComponents(renderers);
			for (const Handle<MeshRenderer>& handle : renderers) {
				const MeshRenderer* renderer = handle.Get();
				const MeshAsset* mesh = renderer ? renderer->GetMesh().Get() : nullptr;
				if (!mesh) {
					continue;
				}
				TreePart& part = prototype.parts.emplace_back();
				part.mesh = renderer->GetMesh();
				for (u32 slot = 0; slot < renderer->GetMaterialCount(); ++slot) {
					part.materials.push_back(renderer->GetMaterial(slot));
				}
				part.local = rootInverse * node.GetWorldMatrix();
				part.castShadows = renderer->GetCastShadows();
				part.receiveShadows = renderer->GetReceiveShadows();
				part.renderingLayerMask = renderer->GetRenderingLayerMask();
				part.levels = LevelsOf(prototype.group.Get(), node);
				if (mesh->bounds.IsValid()) {
					bounds.Encapsulate(mesh->bounds.Transformed(part.local));
				}
			}
			for (u32 child = 0; child < node.GetChildCount(); ++child) {
				if (SceneObject* next = node.GetChild(child).Get()) {
					CollectParts(prototype, *next, rootInverse, bounds);
				}
			}
		}

		bool PartDraws(const LODChoice& choice, u64 levels, u8& outFade, bool& outAbove) {
			outFade = 0;
			outAbove = false;
			if (levels == ~0ull) {
				return true;
			}
			const bool atLevel = choice.level < LODChoice::MAX_LEVELS && ((levels >> choice.level) & 1u) != 0;
			const bool atNext = choice.next < LODChoice::MAX_LEVELS && ((levels >> choice.next) & 1u) != 0;
			if (atLevel && atNext) {
				return true;
			}
			if (atLevel) {
				outFade = static_cast<u8>(255u - choice.keep);
				return choice.keep != 0;
			}
			if (atNext) {
				outFade = choice.keep;
				outAbove = true;
				return choice.keep != 255;
			}
			return false;
		}

		u64 NextRevision() {
			static std::atomic<u64> next{1};
			return next.fetch_add(1, std::memory_order_relaxed);
		}

		f32 RectDistance(const Vec2& low, const Vec2& high, const Vec3& point) {
			const f32 dx = Math::Max(Math::Max(low.x - point.x, point.x - high.x), 0.0f);
			const f32 dz = Math::Max(Math::Max(low.y - point.z, point.z - high.y), 0.0f);
			return std::sqrt(dx * dx + dz * dz);
		}

	} // anonymous namespace

	u64 PackTreeId(PageKey page, u32 index) {
		return ((static_cast<u64>(static_cast<i64>(page.x) + ID_BIAS) & ID_MASK) << 40) | ((static_cast<u64>(static_cast<i64>(page.z) + ID_BIAS) & ID_MASK) << 16) |
			   (index & 0xFFFFu);
	}

	PageKey TreeIdPage(u64 id) {
		PageKey key;
		key.x = static_cast<i32>(static_cast<i64>((id >> 40) & ID_MASK) - ID_BIAS);
		key.z = static_cast<i32>(static_cast<i64>((id >> 16) & ID_MASK) - ID_BIAS);
		return key;
	}

	u32 TreeIdIndex(u64 id) {
		return static_cast<u32>(id & 0xFFFFu);
	}

	TreeField::TreeField(IPageSource& source) : _source(source) {
		_editSerial = source.GetEditSerial();
	}

	TreeField::~TreeField() {
		for (ReadSlot& slot : _reads) {
			if (slot.job.IsValid()) {
				JobSystem::WaitFor(slot.job);
			}
		}
		Clear();
		DestroyPrototypes();
	}

	void TreeField::Clear() {
		for (auto& [id, cell] : _cells) {
			Release(cell);
		}
		_cells.clear();
		_loaded.clear();
	}

	void TreeField::DestroyPrototypes() {
		for (TreePrototype& prototype : _prototypes) {
			if (prototype.root.IsValid()) {
				SceneSystem::DestroyDetached(prototype.root);
			}
		}
		_prototypes.clear();
	}

	void TreeField::NotePrototypes(std::span<const TerrainTreeKind> kinds) {
		bool same = kinds.size() == _prototypes.size();
		for (size_t at = 0; same && at < kinds.size(); ++at) {
			const PrefabAsset* prefab = kinds[at].prefab.Get();
			same = (prefab ? prefab->assetId : Guid{}) == _prototypes[at].prefab;
		}
		if (same) {
			return;
		}
		for (auto& [id, cell] : _cells) {
			Release(cell);
		}
		DestroyPrototypes();
		_prototypes.resize(kinds.size());
		for (size_t at = 0; at < kinds.size(); ++at) {
			TreePrototype& prototype = _prototypes[at];
			const PrefabAsset* prefab = kinds[at].prefab.Get();
			prototype.prefab = prefab ? prefab->assetId : Guid{};
			if (!prototype.prefab.IsValid()) {
				continue;
			}
			prototype.root = SceneSystem::InstantiateDetached(prototype.prefab);
			SceneObject* root = prototype.root.Get();
			if (!root) {
				continue;
			}
			prototype.group = root->GetComponent<LODGroup>();
			AABB bounds;
			CollectParts(prototype, *root, root->GetWorldMatrix().Inverse(), bounds);
			const Vec3 size = bounds.IsValid() ? bounds.Size() : Vec3::Zero();
			prototype.size = Math::Max(size.x, Math::Max(size.y, size.z));
		}
		for (auto& [id, cell] : _cells) {
			cell.fade = -1.0f;
		}
	}

	Vec3 TreeField::LocalOf(const TreeCell& cell, const PageTree& tree) const {
		const TerrainGrid& grid = _source.GetGrid();
		const i32 tilePages = static_cast<i32>(grid.tilePages);
		const f64 tileCells = static_cast<f64>(TileSamples(grid.tilePages) - 1);
		const f64 tileX = static_cast<f64>(FloorDivide(cell.key.x, tilePages));
		const f64 tileZ = static_cast<f64>(FloorDivide(cell.key.z, tilePages));
		const f64 x = (tileX + (tree.x + 0.5) / 65536.0) * tileCells * grid.spacing;
		const f64 z = (tileZ + (tree.z + 0.5) / 65536.0) * tileCells * grid.spacing;
		return Vec3(static_cast<f32>(x), tree.y, static_cast<f32>(z));
	}

	void TreeField::Release(TreeCell& cell) {
		for (InstanceBatch* batch : cell.batches) {
			Delete(batch);
		}
		cell.batches.clear();
		cell.slots.clear();
		cell.fade = -1.0f;
		cell.built = false;
		_revision = NextRevision();
	}

	void TreeField::Build(TreeCell& cell, Handle<SceneObject> owner) {
		Release(cell);
		cell.hidden.resize(cell.trees.size(), u8{0});
		cell.low = Vec2(1e30f, 1e30f);
		cell.high = Vec2(-1e30f, -1e30f);
		cell.tallest = 1.0f;
		cell.lowY = 1e30f;
		cell.highY = -1e30f;
		for (const PageTree& tree : cell.trees) {
			cell.lowY = Math::Min(cell.lowY, tree.y);
			cell.highY = Math::Max(cell.highY, tree.y);
			const Vec3 local = LocalOf(cell, tree);
			cell.low = Vec2(Math::Min(cell.low.x, local.x), Math::Min(cell.low.y, local.z));
			cell.high = Vec2(Math::Max(cell.high.x, local.x), Math::Max(cell.high.y, local.z));
			cell.tallest = Math::Max(cell.tallest, Math::Max(TreeScaleOf(tree.width), TreeScaleOf(tree.height)));
		}
		f32 largest = 0.0f;
		for (const TreePrototype& prototype : _prototypes) {
			largest = Math::Max(largest, prototype.size);
		}
		cell.highY += largest * cell.tallest;
		cell.lodStates.assign(_prototypes.size(), LODFadeState{});
		cell.built = owner.IsValid();
		if (!owner.IsValid()) {
			return;
		}
		for (u32 kind = 0; kind < _prototypes.size(); ++kind) {
			const TreePrototype& prototype = _prototypes[kind];
			if (prototype.parts.empty()) {
				continue;
			}
			_scratch.clear();
			for (size_t at = 0; at < cell.trees.size(); ++at) {
				const PageTree& tree = cell.trees[at];
				if (tree.kind != kind || cell.hidden[at] != 0) {
					continue;
				}
				MeshInstance& instance = _scratch.emplace_back();
				instance.position = LocalOf(cell, tree);
				instance.rotation = Quat::AngleAxis(static_cast<f32>(tree.angle) * ANGLE_STEP, Vec3(0.0f, 1.0f, 0.0f));
				const f32 width = TreeScaleOf(tree.width);
				instance.scale = Vec3(width, TreeScaleOf(tree.height), width);
				instance.color = Color(tree.tint[0] / 255.0f, tree.tint[1] / 255.0f, tree.tint[2] / 255.0f, 1.0f);
			}
			if (_scratch.empty()) {
				continue;
			}
			for (u32 at = 0; at < prototype.parts.size(); ++at) {
				const TreePart& part = prototype.parts[at];
				InstanceBatch* batch = New<InstanceBatch>(MemTag::Scene);
				batch->SetOwner(owner);
				batch->SetMesh(part.mesh);
				batch->SetMaterials(part.materials);
				batch->SetMeshMatrix(part.local);
				batch->SetCastShadows(part.castShadows);
				batch->SetReceiveShadows(part.receiveShadows);
				batch->SetRenderingLayerMask(part.renderingLayerMask);
				batch->SetInstances(_scratch);
				cell.batches.push_back(batch);
				cell.slots.push_back((kind << 16) | at);
			}
		}
	}

	void TreeField::Want(std::span<const TreeView> views, const TreeSettings& settings) {
		const TerrainGrid& grid = _source.GetGrid();
		const f32 pageSize = static_cast<f32>(PAGE_CELLS) * grid.spacing;
		const std::span<const TileCoord> tiles = _source.GetTiles();
		const i32 tilePages = static_cast<i32>(grid.tilePages);
		const auto want = [this](i32 x, i32 z) {
			PageKey key;
			key.x = x;
			key.z = z;
			TreeCell& cell = _cells[PackPageKey(key)];
			cell.key = key;
			cell.wanted = _frame;
		};
		const auto onTile = [&](i32 x, i32 z) {
			const TileCoord tile{FloorDivide(x, tilePages), FloorDivide(z, tilePages)};
			const auto found = std::lower_bound(tiles.begin(), tiles.end(), tile, [](const TileCoord& a, const TileCoord& b) {
				return a.z != b.z ? a.z < b.z : a.x < b.x;
			});
			return found != tiles.end() && found->x == tile.x && found->z == tile.z;
		};
		if (settings.everywhere) {
			for (const TileCoord& tile : tiles) {
				for (i32 z = tile.z * tilePages; z < (tile.z + 1) * tilePages; ++z) {
					for (i32 x = tile.x * tilePages; x < (tile.x + 1) * tilePages; ++x) {
						want(x, z);
					}
				}
			}
			return;
		}
		for (const PageKey& key : settings.collisionPages) {
			if (onTile(key.x, key.z)) {
				want(key.x, key.z);
			}
		}
		if (settings.distance <= 0.0f) {
			return;
		}
		const f32 reach = settings.distance + pageSize;
		for (const TreeView& view : views) {
			const i32 firstX = static_cast<i32>(std::floor((view.origin.x - reach) / pageSize));
			const i32 lastX = static_cast<i32>(std::floor((view.origin.x + reach) / pageSize));
			const i32 firstZ = static_cast<i32>(std::floor((view.origin.z - reach) / pageSize));
			const i32 lastZ = static_cast<i32>(std::floor((view.origin.z + reach) / pageSize));
			for (i32 z = firstZ; z <= lastZ; ++z) {
				for (i32 x = firstX; x <= lastX; ++x) {
					const Vec2 low(static_cast<f32>(x) * pageSize, static_cast<f32>(z) * pageSize);
					if (RectDistance(low, low + Vec2(pageSize, pageSize), view.origin) > settings.distance) {
						continue;
					}
					if (onTile(x, z)) {
						want(x, z);
					}
				}
			}
		}
	}

	void TreeField::Drop() {
		for (auto it = _cells.begin(); it != _cells.end();) {
			TreeCell& cell = it->second;
			if (cell.wanted + 2 >= _frame || cell.reading) {
				++it;
				continue;
			}
			Release(cell);
			it = _cells.erase(it);
		}
	}

	void TreeField::StartReads() {
		for (auto& [packed, cell] : _cells) {
			if (cell.reading || (cell.ready && !cell.stale) || cell.wanted != _frame) {
				continue;
			}
			ReadSlot* free = nullptr;
			for (ReadSlot& slot : _reads) {
				if (!free && slot.phase.load(std::memory_order_acquire) == PHASE_IDLE) {
					free = &slot;
				}
			}
			if (!free) {
				return;
			}
			free->key = cell.key;
			free->ok = false;
			free->phase.store(PHASE_RUNNING, std::memory_order_release);
			cell.reading = true;
			cell.stale = false;
			ReadSlot* target = free;
			IPageSource* source = &_source;
			++_counters.reads;
			if (JobSystem::GetWorkerCount() == 0) {
				target->ok = source->ReadTrees(target->key, target->trees);
				target->phase.store(PHASE_DONE, std::memory_order_release);
				continue;
			}
			target->job = JobSystem::Submit(
				[source, target]() {
					target->ok = source->ReadTrees(target->key, target->trees);
					target->phase.store(PHASE_DONE, std::memory_order_release);
				},
				JobType::LongRunning);
		}
	}

	void TreeField::FinishReads(Handle<SceneObject> owner) {
		for (ReadSlot& slot : _reads) {
			if (slot.phase.load(std::memory_order_acquire) != PHASE_DONE) {
				continue;
			}
			slot.job = {};
			const auto found = _cells.find(PackPageKey(slot.key));
			if (found != _cells.end()) {
				TreeCell& cell = found->second;
				cell.reading = false;
				if (!slot.ok) {
					SLT_LOG_WARN("Terrain", "trees of page ({}, {}) couldn't be read (retried when its tile changes)", slot.key.x, slot.key.z);
					slot.trees.clear();
				}
				if (!cell.stale && (slot.ok || !cell.ready)) {
					cell.trees = std::move(slot.trees);
					cell.hidden.assign(cell.trees.size(), u8{0});
					Build(cell, owner);
					cell.ready = true;
					_loaded.push_back(cell.key);
				}
			}
			slot.trees.clear();
			slot.phase.store(PHASE_IDLE, std::memory_order_release);
		}
	}

	void TreeField::ApplyEdits(Handle<SceneObject> owner) {
		const u64 serial = _source.GetEditSerial();
		if (serial == _editSerial) {
			return;
		}
		const bool kept = _source.ListEdits(_editSerial, _edits);
		_editSerial = serial;
		for (auto& [packed, cell] : _cells) {
			bool touched = !kept;
			const i32 firstX = cell.key.x * static_cast<i32>(PAGE_CELLS);
			const i32 firstZ = cell.key.z * static_cast<i32>(PAGE_CELLS);
			const i32 last = static_cast<i32>(PAGE_CELLS);
			for (const PageEdit& edit : _edits) {
				touched = touched || (edit.firstX <= firstX + last && edit.lastX >= firstX && edit.firstZ <= firstZ + last && edit.lastZ >= firstZ);
			}
			if (!touched) {
				continue;
			}
			if (cell.reading || !cell.ready) {
				cell.stale = true;
				continue;
			}
			Vector<PageTree> trees{GetMemoryResource(MemTag::Scene)};
			if (!_source.ReadTrees(cell.key, trees)) {
				cell.stale = true;
				continue;
			}
			cell.trees = std::move(trees);
			cell.hidden.assign(cell.trees.size(), u8{0});
			Build(cell, owner);
		}
	}

	void TreeField::Place(std::span<const TreeView> views, const TreeSettings& settings) {
		const f64 now = Time::GetUnscaledTime();
		const f32 band = Math::Max(settings.distance * TREE_FADE_SHARE, 1e-3f);
		_counters.drawnBatches = 0;
		for (auto& [packed, cell] : _cells) {
			if (!cell.ready || cell.batches.empty()) {
				continue;
			}
			const TreeView* nearest = nullptr;
			f32 reach = 1e30f;
			for (const TreeView& view : views) {
				const f32 distance = RectDistance(cell.low, cell.high, view.origin);
				if (distance < reach) {
					reach = distance;
					nearest = &view;
				}
			}
			const f32 fade = settings.draw && nearest ? Math::Clamp((settings.distance - reach) / band, 0.0f, 1.0f) : 0.0f;
			const bool scaled = fade != cell.fade;
			cell.fade = fade;
			u32 lastKind = ~0u;
			LODChoice choice;
			for (size_t at = 0; at < cell.batches.size(); ++at) {
				InstanceBatch& batch = *cell.batches[at];
				const u32 kind = cell.slots[at] >> 16;
				const TreePrototype& prototype = _prototypes[kind];
				const TreePart& part = prototype.parts[cell.slots[at] & 0xFFFFu];
				if (kind != lastKind) {
					lastKind = kind;
					choice = LODChoice{};
					const LODGroup* group = prototype.group.Get();
					if (group && nearest && group->GetLevelCount() > 0) {
						const f32 metric = nearest->perspective ? Math::Max(reach, 1e-4f) : 1.0f;
						const f32 height = prototype.size * cell.tallest * nearest->lodScale / metric;
						choice = group->GetFadeMode() == LODFadeMode::AnimatedCrossFade ? group->Choose(height, cell.lodStates[kind], now)
																						: group->Choose(height);
					}
				}
				u8 lodFade = 0;
				bool above = false;
				const bool drawn = fade > 0.0f && (prototype.group.IsValid() ? PartDraws(choice, part.levels, lodFade, above) : true);
				if (scaled && fade > 0.0f) {
					batch.SetMeshMatrix(Mat4::Scale(Vec3(fade, fade, fade)) * part.local);
				}
				batch.SetLODFade(lodFade, above);
				batch.SetDrawn(drawn);
				_counters.drawnBatches += drawn ? 1u : 0u;
			}
		}
	}

	void TreeField::Tick(std::span<const TreeView> views, std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings) {
		SLT_PROFILE_ZONE("Terrain.Trees");
		++_frame;
		_owner = owner;
		NotePrototypes(kinds);
		FinishReads(owner);
		ApplyEdits(owner);
		Want(views, settings);
		Drop();
		StartReads();
		for (auto& [packed, cell] : _cells) {
			if (cell.ready && !cell.built && !cell.trees.empty() && owner.IsValid()) {
				Build(cell, owner);
			}
		}
		Place(views, settings);
		_counters.cells = 0;
		_counters.trees = 0;
		_counters.batches = 0;
		for (const auto& [packed, cell] : _cells) {
			_counters.cells += cell.ready ? 1u : 0u;
			_counters.trees += static_cast<u32>(cell.trees.size());
			_counters.batches += static_cast<u32>(cell.batches.size());
		}
	}

	bool TreeField::Finish(std::span<const TreeView> views, std::span<const TerrainTreeKind> kinds, Handle<SceneObject> owner, const TreeSettings& settings,
						   f64 timeoutSeconds) {
		const auto start = std::chrono::steady_clock::now();
		for (;;) {
			Tick(views, kinds, owner, settings);
			bool idle = true;
			for (const ReadSlot& slot : _reads) {
				idle = idle && slot.phase.load(std::memory_order_acquire) == PHASE_IDLE;
			}
			for (const auto& [packed, cell] : _cells) {
				idle = idle && cell.ready && !cell.stale && !cell.reading;
			}
			if (idle) {
				return true;
			}
			if (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() > timeoutSeconds) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

	void TreeField::FindTrees(const Vec3& center, f32 radius, const Vec3& origin, Vector<TerrainTree>& out) const {
		const f32 squared = radius * radius;
		for (const auto& [packed, cell] : _cells) {
			if (!cell.ready || cell.trees.empty() || RectDistance(cell.low, cell.high, center) > radius) {
				continue;
			}
			for (size_t at = 0; at < cell.trees.size(); ++at) {
				if (cell.hidden[at] != 0) {
					continue;
				}
				const PageTree& tree = cell.trees[at];
				const Vec3 local = LocalOf(cell, tree);
				const f32 dx = local.x - center.x;
				const f32 dz = local.z - center.z;
				if (dx * dx + dz * dz > squared) {
					continue;
				}
				TerrainTree& found = out.emplace_back();
				found.id = PackTreeId(cell.key, static_cast<u32>(at));
				found.kind = tree.kind;
				found.position = local + origin;
				found.rotation = static_cast<f32>(tree.angle) * ANGLE_STEP;
				found.widthScale = TreeScaleOf(tree.width);
				found.heightScale = TreeScaleOf(tree.height);
			}
		}
	}

	bool TreeField::SetHidden(u64 id, bool hidden) {
		const auto found = _cells.find(PackPageKey(TreeIdPage(id)));
		const u32 index = TreeIdIndex(id);
		if (found == _cells.end() || !found->second.ready || index >= found->second.trees.size()) {
			return false;
		}
		TreeCell& cell = found->second;
		const u8 value = hidden ? u8{1} : u8{0};
		if (cell.hidden[index] != value) {
			cell.hidden[index] = value;
			Build(cell, _owner);
		}
		return true;
	}

	bool TreeField::GetCellBounds(PageKey key, AABB& out) const {
		const auto found = _cells.find(PackPageKey(key));
		if (found == _cells.end() || !found->second.ready || found->second.trees.empty()) {
			return false;
		}
		const f32 pageSize = static_cast<f32>(PAGE_CELLS) * _source.GetGrid().spacing;
		const Vec3 low(static_cast<f32>(key.x) * pageSize, found->second.lowY, static_cast<f32>(key.z) * pageSize);
		out = AABB(low, Vec3(low.x + pageSize, found->second.highY, low.z + pageSize));
		return true;
	}

	bool TreeField::IsHidden(u64 id) const {
		const auto found = _cells.find(PackPageKey(TreeIdPage(id)));
		const u32 index = TreeIdIndex(id);
		return found != _cells.end() && index < found->second.hidden.size() && found->second.hidden[index] != 0;
	}

} // namespace Shalltear::TerrainImpl
