#include "Draw/Selection.h"

#include "Draw/TerrainGPU.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr f32 MIN_REACH = 1e-3f;

		struct Ordered {
			u32 index = 0;
			f32 distance = 0.0f;
		};

		bool Before(const Ordered& a, const Ordered& b) {
			return a.distance != b.distance ? a.distance < b.distance : a.index < b.index;
		}

		void SortNearestFirst(Ordered* items, u32 count) {
			for (u32 at = 1; at < count; ++at) {
				const Ordered item = items[at];
				u32 to = at;
				for (; to > 0 && Before(item, items[to - 1]); --to) {
					items[to] = items[to - 1];
				}
				items[to] = item;
			}
		}

		PageKey ChildKey(PageKey key, u32 qx, u32 qz) {
			return PageKey{key.x * 2 + static_cast<i32>(qx), key.z * 2 + static_cast<i32>(qz), static_cast<u8>(key.level - 1)};
		}

	} // anonymous namespace

	PatchSelector::PatchSelector() {
		_patches.reserve(1024);
	}

	u32 PatchSelector::Select(const PageStore& store, const SelectionView& view) {
		_store = &store;
		_view = &view;
		_patches.clear();
		_visited = 0;
		std::fill(std::begin(_chain), std::end(_chain), NO_NODE_ERROR);
		const u32 top = store.GetTopLevel();
		i32 firstX = 0;
		i32 firstZ = 0;
		i32 lastX = 0;
		i32 lastZ = 0;
		if (!store.GetPageRange(top, firstX, firstZ, lastX, lastZ)) {
			return 0;
		}
		Ordered order[4];
		PageKey keys[4];
		ResidentPage pages[4];
		u32 count = 0;
		for (i32 z = firstZ; z <= lastZ; ++z) {
			for (i32 x = firstX; x <= lastX && count < 4; ++x) {
				const PageKey key{x, z, static_cast<u8>(top)};
				const ResidentPage page = store.FindResidentPage(key);
				if (!page.data || page.data->nodes[0].IsEmpty()) {
					continue;
				}
				keys[count] = key;
				pages[count] = page;
				order[count] = Ordered{count, Nearest(NodeBox(key, page.data->nodes[0], 0, 0, 0))};
				++count;
			}
		}
		SortNearestFirst(order, count);
		for (u32 at = 0; at < count; ++at) {
			VisitPage(keys[order[at].index], pages[order[at].index]);
		}
		return static_cast<u32>(_patches.size());
	}

	void PatchSelector::VisitPage(PageKey key, const ResidentPage& page) {
		if (key.level == 0) {
			VisitRoot(key, page);
			return;
		}
		const f32 childRing = Ring(key.level - 1);
		const bool arrived = page.arrival >= 1.0f;
		Ordered quarters[4];
		Box boxes[4];
		ResidentPage children[4];
		bool any = false;
		for (u32 quarter = 0; quarter < 4; ++quarter) {
			const u32 qx = quarter & 1;
			const u32 qz = quarter >> 1;
			const PageNode& node = page.data->nodes[NodeIndex(1, qx, qz)];
			f32 distance = 0.0f;
			if (!node.IsEmpty()) {
				boxes[quarter] = NodeBox(key, node, 1, qx, qz);
				distance = Nearest(boxes[quarter]);
				if (arrived && distance < childRing) {
					children[quarter] = _store->FindResidentPage(ChildKey(key, qx, qz));
					any = any || children[quarter].data != nullptr;
				}
			}
			quarters[quarter] = Ordered{quarter, distance};
		}
		if (!any) {
			VisitRoot(key, page);
			return;
		}
		const u32 rootLevel = key.level + NODE_DEPTHS - 1;
		_chain[rootLevel] = std::min(page.data->nodes[0].error, _chain[rootLevel + 1]);
		SortNearestFirst(quarters, 4);
		for (const Ordered& ordered : quarters) {
			const u32 qx = ordered.index & 1;
			const u32 qz = ordered.index >> 1;
			if (children[ordered.index].data) {
				VisitPage(ChildKey(key, qx, qz), children[ordered.index]);
			} else if (page.data->nodes[NodeIndex(1, qx, qz)].IsEmpty()) {
				++_visited;
			} else {
				VisitNode(key, page, 1, qx, qz, boxes[ordered.index], ordered.distance);
			}
		}
	}

	void PatchSelector::VisitRoot(PageKey key, const ResidentPage& page) {
		const PageNode& root = page.data->nodes[0];
		if (root.IsEmpty()) {
			++_visited;
			return;
		}
		const Box box = NodeBox(key, root, 0, 0, 0);
		VisitNode(key, page, 0, 0, 0, box, Nearest(box));
	}

	void PatchSelector::VisitNode(PageKey key, const ResidentPage& page, u32 depth, u32 x, u32 z, const Box& box, f32 nearest) {
		++_visited;
		if (Outside(box)) {
			return;
		}
		const u32 index = NodeIndex(depth, x, z);
		const PageNode& node = page.data->nodes[index];
		const SelectionView& view = *_view;
		const TerrainGrid& grid = _store->GetGrid();
		const u32 level = key.level + NODE_DEPTHS - 1 - depth;
		const u16 error = std::min(node.error, _chain[level + 1]);
		_chain[level] = error;
		bool emit = depth == NODE_DEPTHS - 1 || level <= view.finestLevel || nearest >= Ring(level - 1);
		if (!emit) {
			const f32 reach = view.perspective ? std::max(nearest, MIN_REACH) : 1.0f;
			const f32 projected = static_cast<f32>(error) * grid.heightStep * view.scale / reach;
			const f32 childCell = grid.spacing * static_cast<f32>(1u << (level - 1));
			emit = projected <= view.pixelError || childCell * view.scale / reach < 1.0f;
		}
		if (emit) {
			SelectedPatch patch;
			patch.page = key;
			patch.slot = page.slot;
			patch.node = static_cast<u16>(index);
			patch.depth = static_cast<u8>(depth);
			patch.level = static_cast<u8>(level);
			std::copy_n(_chain + level + 1, PATCH_ANCESTORS, patch.errors);
			patch.nearest = nearest;
			patch.farthest = Farthest(box);
			_patches.push_back(patch);
			return;
		}
		Ordered children[4];
		Box boxes[4];
		u32 count = 0;
		for (u32 child = 0; child < 4; ++child) {
			const u32 cx = x * 2 + (child & 1);
			const u32 cz = z * 2 + (child >> 1);
			const PageNode& under = page.data->nodes[NodeIndex(depth + 1, cx, cz)];
			if (under.IsEmpty()) {
				++_visited;
				continue;
			}
			boxes[child] = NodeBox(key, under, depth + 1, cx, cz);
			children[count++] = Ordered{child, Nearest(boxes[child])};
		}
		SortNearestFirst(children, count);
		for (u32 at = 0; at < count; ++at) {
			const u32 child = children[at].index;
			VisitNode(key, page, depth + 1, x * 2 + (child & 1), z * 2 + (child >> 1), boxes[child], children[at].distance);
		}
	}

	f32 PatchSelector::Ring(u32 level) const {
		return _view->fullDistance * static_cast<f32>(1u << level);
	}

	PatchSelector::Box PatchSelector::NodeBox(PageKey key, const PageNode& node, u32 depth, u32 x, u32 z) const {
		const TerrainGrid& grid = _store->GetGrid();
		const f32 pageSize = _store->GetPageSize(key.level);
		const f32 size = pageSize / static_cast<f32>(1u << depth);
		Box box;
		box.low = Vec3(static_cast<f32>(key.x) * pageSize + static_cast<f32>(x) * size, grid.heightBase + static_cast<f32>(node.lowest) * grid.heightStep,
					   static_cast<f32>(key.z) * pageSize + static_cast<f32>(z) * size);
		box.high = Vec3(box.low.x + size, grid.heightBase + static_cast<f32>(node.highest) * grid.heightStep, box.low.z + size);
		return box;
	}

	bool PatchSelector::Outside(const Box& box) const {
		for (u32 at = 0; at < _view->planeCount; ++at) {
			const Plane& plane = _view->planes[at];
			const Vec3 far(plane.normal.x >= 0.0f ? box.high.x : box.low.x, plane.normal.y >= 0.0f ? box.high.y : box.low.y,
						   plane.normal.z >= 0.0f ? box.high.z : box.low.z);
			if (plane.SignedDistance(far) < 0.0f) {
				return true;
			}
		}
		return false;
	}

	f32 PatchSelector::Nearest(const Box& box) const {
		const Vec3& at = _view->viewpoint;
		const f32 dx = std::max({box.low.x - at.x, at.x - box.high.x, 0.0f});
		const f32 dy = std::max({box.low.y - at.y, at.y - box.high.y, 0.0f});
		const f32 dz = std::max({box.low.z - at.z, at.z - box.high.z, 0.0f});
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}

	f32 PatchSelector::Farthest(const Box& box) const {
		const Vec3& at = _view->viewpoint;
		const f32 dx = std::max(std::abs(box.low.x - at.x), std::abs(box.high.x - at.x));
		const f32 dy = std::max(std::abs(box.low.y - at.y), std::abs(box.high.y - at.y));
		const f32 dz = std::max(std::abs(box.low.z - at.z), std::abs(box.high.z - at.z));
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}

} // namespace Shalltear::TerrainImpl
