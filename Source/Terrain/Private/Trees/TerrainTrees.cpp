#include "Shalltear/Terrain/Terrain.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainEvents.h"

#include "TerrainRuntime.h"
#include "Trees/TreeField.h"

namespace Shalltear {

	namespace {

		constexpr f32 MOST_TREE_DISTANCE = 16384.0f;

		f32 LODBias() {
			const GraphicsProfile* profile = RenderSystem::GetActiveProfile();
			return profile ? profile->lodBias : 1.0f;
		}

		Vec3 OriginOf(const Terrain& terrain) {
			const SceneObject* owner = terrain.GetOwner().Get();
			return owner ? owner->GetWorldPosition() : Vec3{};
		}

		void PublishLoaded(Terrain& terrain, TerrainImpl::TreeField& trees) {
			const Vec3 origin = OriginOf(terrain);
			const Handle<Terrain> handle(&terrain);
			for (const TerrainImpl::PageKey& key : trees.GetLoaded()) {
				AABB bounds;
				if (!trees.GetCellBounds(key, bounds)) {
					continue;
				}
				TerrainRegionEvent payload;
				payload.terrain = handle;
				payload.bounds = AABB(bounds.min + origin, bounds.max + origin);
				TerrainEvents::TreeCellLoaded.Publish(EventBus::GetGlobal(), payload);
			}
			trees.ClearLoaded();
		}

		TerrainImpl::TreeSettings TreeSettingsOf(f32 distance, bool draw, bool everywhere, std::span<const TerrainImpl::PageKey> collisionPages) {
			TerrainImpl::TreeSettings settings;
			settings.distance = Math::Clamp(distance, 0.0f, MOST_TREE_DISTANCE) * LODBias();
			settings.draw = draw;
			settings.everywhere = everywhere;
			settings.collisionPages = collisionPages;
			return settings;
		}

	} // anonymous namespace

	void Terrain::TickTrees() {
		const TerrainAsset* asset = _asset.Get();
		if (!_runtime || !asset) {
			return;
		}
		TerrainImpl::TreeField& trees = _runtime->GetTrees();
		const bool draw = _draw && _drawDetailsAndTrees && RenderSystem::GetDevice() != nullptr;
		const bool any = !asset->trees.empty();
		const std::span<const TerrainImpl::PageKey> collision = any ? _runtime->GetStore().GetCollisionKeys() : std::span<const TerrainImpl::PageKey>{};
		_runtime->TickTrees(asset->trees, draw ? GetOwner() : Handle<SceneObject>{}, TreeSettingsOf(any ? _treeDistance : 0.0f, draw, any && _loadAllTrees, collision));
		PublishLoaded(*this, trees);
	}

	bool Terrain::FinishTrees(f64 timeoutSeconds) {
		const TerrainAsset* asset = _asset.Get();
		if (!_runtime || !asset || asset->trees.empty()) {
			return true;
		}
		const bool draw = _draw && _drawDetailsAndTrees && RenderSystem::GetDevice() != nullptr;
		const bool done = _runtime->FinishTrees(asset->trees, draw ? GetOwner() : Handle<SceneObject>{},
												TreeSettingsOf(_treeDistance, draw, _loadAllTrees, _runtime->GetStore().GetCollisionKeys()), timeoutSeconds);
		PublishLoaded(*this, _runtime->GetTrees());
		return done;
	}

	void Terrain::FindTrees(const Vec3& center, f32 radius, Vector<TerrainTree>& out) const {
		out.clear();
		if (!_runtime || radius < 0.0f) {
			return;
		}
		const Vec3 origin = OriginOf(*this);
		_runtime->GetTrees().FindTrees(center - origin, radius, origin, out);
	}

	bool Terrain::SetTreeHidden(u64 id, bool hidden) {
		return _runtime && _runtime->GetTrees().SetHidden(id, hidden);
	}

	bool Terrain::IsTreeHidden(u64 id) const {
		return _runtime && _runtime->GetTrees().IsHidden(id);
	}

	u32 Terrain::GetTreeCount() const {
		return _runtime ? _runtime->GetTrees().GetCounters().trees : 0u;
	}

	u64 Terrain::GetTreeRevision() const {
		return _runtime ? _runtime->GetTrees().GetRevision() : 0u;
	}

} // namespace Shalltear
