#include "Queries/Queries.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr f32 NO_ENTRY = std::numeric_limits<f32>::infinity();

		struct Corners {
			f32 h00 = 0.0f;
			f32 h10 = 0.0f;
			f32 h01 = 0.0f;
			f32 h11 = 0.0f;
		};

		bool HasHeights(const PageData* page) {
			return page && page->heights.size() >= PAGE_SAMPLE_COUNT;
		}

		Corners CornersOf(const TerrainGrid& grid, const PageData& page, u32 cellX, u32 cellZ) {
			const u16* row = page.heights.data() + static_cast<size_t>(cellZ) * PAGE_SAMPLES + cellX;
			auto height = [&grid](u16 sample) { return grid.heightBase + static_cast<f32>(sample) * grid.heightStep; };
			return Corners{height(row[0]), height(row[1]), height(row[PAGE_SAMPLES]), height(row[PAGE_SAMPLES + 1])};
		}

		Vec3 TriangleNormal(const Corners& corners, bool far, f32 cell) {
			const f32 slopeX = far ? corners.h11 - corners.h01 : corners.h10 - corners.h00;
			const f32 slopeZ = far ? corners.h11 - corners.h10 : corners.h01 - corners.h00;
			return Vec3(-slopeX, cell, -slopeZ).Normalized();
		}

		u8 SurfaceOf(const PageData& page, PageKey key, u32 cellX, u32 cellZ) {
			if (key.level != 0 || page.surface.size() != static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS) {
				return NO_LAYER;
			}
			return page.surface[static_cast<size_t>(cellZ) * PAGE_CELLS + cellX];
		}

		bool HasSurface(const PageData& page, PageKey key) {
			return key.level == 0 && page.surface.size() == static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS;
		}

		class RayWalk {
		public:
			RayWalk(const PageStore& store, const Ray& ray, f32 maxDistance)
				: _store(store), _grid(store.GetGrid()), _best(maxDistance) {
				_origin[0] = ray.origin.x;
				_origin[1] = ray.origin.y;
				_origin[2] = ray.origin.z;
				_direction[0] = ray.direction.x;
				_direction[1] = ray.direction.y;
				_direction[2] = ray.direction.z;
			}

			bool Run(TerrainHit& out) {
				const u32 top = _store.GetTopLevel();
				i32 firstX = 0;
				i32 firstZ = 0;
				i32 lastX = 0;
				i32 lastZ = 0;
				if (!_store.GetPageRange(top, firstX, firstZ, lastX, lastZ)) {
					return false;
				}
				struct Entry {
					PageKey key;
					const PageData* page = nullptr;
					f32 enter = NO_ENTRY;
				};
				Entry pages[4];
				u32 count = 0;
				for (i32 z = firstZ; z <= lastZ; ++z) {
					for (i32 x = firstX; x <= lastX && count < 4; ++x) {
						const PageKey key{x, z, static_cast<u8>(top)};
						const PageData* page = _store.FindResident(key);
						f32 enter = 0.0f;
						if (HasHeights(page) && Enters(key, *page, 0, 0, 0, enter)) {
							pages[count++] = Entry{key, page, enter};
						}
					}
				}
				std::sort(pages, pages + count, [](const Entry& a, const Entry& b) { return a.enter < b.enter; });
				for (u32 at = 0; at < count; ++at) {
					if (pages[at].enter <= _best) {
						VisitNode(pages[at].key, *pages[at].page, 0, 0, 0);
					}
				}
				if (_hit) {
					out = _result;
				}
				return _hit;
			}
		private:
			bool Box(PageKey key, const PageNode& node, u32 depth, u32 nodeX, u32 nodeZ, f32 low[3], f32 high[3]) const {
				if (node.IsEmpty()) {
					return false;
				}
				const f32 pageSize = _store.GetPageSize(key.level);
				const f32 size = pageSize / static_cast<f32>(1u << depth);
				low[0] = static_cast<f32>(key.x) * pageSize + static_cast<f32>(nodeX) * size;
				low[2] = static_cast<f32>(key.z) * pageSize + static_cast<f32>(nodeZ) * size;
				high[0] = low[0] + size;
				high[2] = low[2] + size;
				low[1] = _grid.heightBase + static_cast<f32>(node.lowest) * _grid.heightStep;
				high[1] = _grid.heightBase + static_cast<f32>(node.highest) * _grid.heightStep;
				return true;
			}

			bool Slabs(const f32 low[3], const f32 high[3], f32& enter, f32& exit) const {
				f32 from = 0.0f;
				f32 to = _best;
				for (u32 axis = 0; axis < 3; ++axis) {
					if (_direction[axis] == 0.0f) {
						if (_origin[axis] < low[axis] || _origin[axis] > high[axis]) {
							return false;
						}
						continue;
					}
					f32 near = (low[axis] - _origin[axis]) / _direction[axis];
					f32 far = (high[axis] - _origin[axis]) / _direction[axis];
					if (near > far) {
						std::swap(near, far);
					}
					from = std::max(from, near);
					to = std::min(to, far);
					if (from > to) {
						return false;
					}
				}
				enter = from;
				exit = to;
				return true;
			}

			bool Enters(PageKey key, const PageData& page, u32 depth, u32 nodeX, u32 nodeZ, f32& enter) const {
				f32 low[3];
				f32 high[3];
				f32 exit = 0.0f;
				return Box(key, page.nodes[NodeIndex(depth, nodeX, nodeZ)], depth, nodeX, nodeZ, low, high) && Slabs(low, high, enter, exit);
			}

			void VisitNode(PageKey key, const PageData& page, u32 depth, u32 nodeX, u32 nodeZ) {
				if (depth == 1 && key.level > 0) {
					const PageKey child{key.x * 2 + static_cast<i32>(nodeX), key.z * 2 + static_cast<i32>(nodeZ), static_cast<u8>(key.level - 1)};
					const PageData* finer = _store.FindResident(child);
					if (HasHeights(finer)) {
						f32 enter = 0.0f;
						if (Enters(child, *finer, 0, 0, 0, enter) && enter <= _best) {
							VisitNode(child, *finer, 0, 0, 0);
						}
						return;
					}
				}
				if (depth == NODE_DEPTHS - 1) {
					f32 low[3];
					f32 high[3];
					f32 enter = 0.0f;
					f32 exit = 0.0f;
					if (Box(key, page.nodes[NodeIndex(depth, nodeX, nodeZ)], depth, nodeX, nodeZ, low, high) && Slabs(low, high, enter, exit)) {
						TraceCells(key, page, nodeX * PATCH_CELLS, nodeZ * PATCH_CELLS, enter, exit);
					}
					return;
				}
				struct Child {
					u32 x = 0;
					u32 z = 0;
					f32 enter = NO_ENTRY;
				};
				Child children[4];
				u32 count = 0;
				for (u32 child = 0; child < 4; ++child) {
					const u32 x = nodeX * 2 + (child & 1);
					const u32 z = nodeZ * 2 + (child >> 1);
					f32 enter = 0.0f;
					if (Enters(key, page, depth + 1, x, z, enter)) {
						children[count++] = Child{x, z, enter};
					}
				}
				std::sort(children, children + count, [](const Child& a, const Child& b) { return a.enter < b.enter; });
				for (u32 at = 0; at < count; ++at) {
					if (children[at].enter <= _best) {
						VisitNode(key, page, depth + 1, children[at].x, children[at].z);
					}
				}
			}

			void TraceCells(PageKey key, const PageData& page, u32 firstX, u32 firstZ, f32 enter, f32 exit) {
				const f32 pageSize = _store.GetPageSize(key.level);
				const f32 cell = _grid.spacing * static_cast<f32>(1u << key.level);
				const f32 pageX = static_cast<f32>(key.x) * pageSize;
				const f32 pageZ = static_cast<f32>(key.z) * pageSize;
				const f32 startX = _origin[0] + _direction[0] * enter;
				const f32 startZ = _origin[2] + _direction[2] * enter;
				const i32 last = static_cast<i32>(PATCH_CELLS) - 1;
				i32 x = std::clamp(static_cast<i32>(std::floor((startX - pageX) / cell)) - static_cast<i32>(firstX), 0, last);
				i32 z = std::clamp(static_cast<i32>(std::floor((startZ - pageZ) / cell)) - static_cast<i32>(firstZ), 0, last);
				const i32 stepX = _direction[0] > 0.0f ? 1 : (_direction[0] < 0.0f ? -1 : 0);
				const i32 stepZ = _direction[2] > 0.0f ? 1 : (_direction[2] < 0.0f ? -1 : 0);
				auto crossing = [&](u32 axis, i32 index, i32 step, f32 base) {
					if (step == 0) {
						return NO_ENTRY;
					}
					const f32 edge = base + static_cast<f32>(index + (step > 0 ? 1 : 0)) * cell;
					return (edge - _origin[axis]) / _direction[axis];
				};
				f32 nextX = crossing(0, x + static_cast<i32>(firstX), stepX, pageX);
				f32 nextZ = crossing(2, z + static_cast<i32>(firstZ), stepZ, pageZ);
				const f32 deltaX = stepX != 0 ? cell / std::abs(_direction[0]) : NO_ENTRY;
				const f32 deltaZ = stepZ != 0 ? cell / std::abs(_direction[2]) : NO_ENTRY;
				const bool surface = HasSurface(page, key);
				const bool spansTiles = key.level >= _store.GetTileLevels();
				const f32 groundSize = _store.GetPageSize(0);
				for (;;) {
					const u32 cellX = firstX + static_cast<u32>(x);
					const u32 cellZ = firstZ + static_cast<u32>(z);
					const bool open = surface && page.surface[static_cast<size_t>(cellZ) * PAGE_CELLS + cellX] == NO_LAYER;
					const bool outside = spansTiles && !_store.Exists(PageKey{PageCoordOf(pageX + (static_cast<f32>(cellX) + 0.5f) * cell, groundSize),
																			  PageCoordOf(pageZ + (static_cast<f32>(cellZ) + 0.5f) * cell, groundSize), 0});
					if (!open && !outside && HitCell(key, page, cellX, cellZ, pageX, pageZ, cell)) {
						return;
					}
					const f32 leave = std::min(nextX, nextZ);
					if (leave > exit || leave > _best) {
						return;
					}
					if (nextX < nextZ) {
						x += stepX;
						nextX += deltaX;
					} else {
						z += stepZ;
						nextZ += deltaZ;
					}
					if (x < 0 || x > last || z < 0 || z > last) {
						return;
					}
				}
			}

			bool HitTriangle(const Vec3& a, const Vec3& b, const Vec3& c, f32& distance) const {
				const Vec3 origin(_origin[0], _origin[1], _origin[2]);
				const Vec3 direction(_direction[0], _direction[1], _direction[2]);
				const Vec3 edge1 = b - a;
				const Vec3 edge2 = c - a;
				const Vec3 p = Vec3::Cross(direction, edge2);
				const f32 determinant = Vec3::Dot(edge1, p);
				if (std::abs(determinant) < 1e-12f) {
					return false;
				}
				const f32 inverse = 1.0f / determinant;
				const Vec3 s = origin - a;
				const f32 u = Vec3::Dot(s, p) * inverse;
				if (u < 0.0f || u > 1.0f) {
					return false;
				}
				const Vec3 q = Vec3::Cross(s, edge1);
				const f32 v = Vec3::Dot(direction, q) * inverse;
				if (v < 0.0f || u + v > 1.0f) {
					return false;
				}
				distance = Vec3::Dot(edge2, q) * inverse;
				return distance >= 0.0f && distance <= _best;
			}

			bool HitCell(PageKey key, const PageData& page, u32 cellX, u32 cellZ, f32 pageX, f32 pageZ, f32 cell) {
				const Corners corners = CornersOf(_grid, page, cellX, cellZ);
				const f32 x0 = pageX + static_cast<f32>(cellX) * cell;
				const f32 z0 = pageZ + static_cast<f32>(cellZ) * cell;
				const Vec3 p00(x0, corners.h00, z0);
				const Vec3 p10(x0 + cell, corners.h10, z0);
				const Vec3 p01(x0, corners.h01, z0 + cell);
				const Vec3 p11(x0 + cell, corners.h11, z0 + cell);
				f32 near = 0.0f;
				f32 far = 0.0f;
				const bool hitNear = HitTriangle(p00, p01, p10, near);
				const bool hitFar = HitTriangle(p10, p01, p11, far);
				if (!hitNear && !hitFar) {
					return false;
				}
				const bool useFar = hitFar && (!hitNear || far < near);
				_best = useFar ? far : near;
				_hit = true;
				_result.distance = _best;
				_result.point = Vec3(_origin[0], _origin[1], _origin[2]) + Vec3(_direction[0], _direction[1], _direction[2]) * _best;
				_result.normal = TriangleNormal(corners, useFar, cell);
				const u8 value = SurfaceOf(page, key, cellX, cellZ);
				_result.layer = value == NO_LAYER ? NO_TERRAIN_LAYER : value;
				return true;
			}

			const PageStore& _store;
			const TerrainGrid& _grid;
			f32 _origin[3] = {};
			f32 _direction[3] = {};
			f32 _best = 0.0f;
			bool _hit = false;
			TerrainHit _result;
		};

	} // anonymous namespace

	bool SampleAt(const PageStore& store, const Vec3& local, TerrainSample& out) {
		if (!std::isfinite(local.x) || !std::isfinite(local.z)) {
			return false;
		}
		const f32 groundSize = store.GetPageSize(0);
		if (!store.Exists(PageKey{PageCoordOf(local.x, groundSize), PageCoordOf(local.z, groundSize), 0})) {
			return false;
		}
		const TerrainGrid& grid = store.GetGrid();
		for (u32 level = 0; level <= store.GetTopLevel(); ++level) {
			const f32 pageSize = store.GetPageSize(level);
			const PageKey key{PageCoordOf(local.x, pageSize), PageCoordOf(local.z, pageSize), static_cast<u8>(level)};
			const PageData* page = store.FindResident(key);
			if (!HasHeights(page)) {
				continue;
			}
			const f32 cell = grid.spacing * static_cast<f32>(1u << level);
			const f32 u = (local.x - static_cast<f32>(key.x) * pageSize) / cell;
			const f32 v = (local.z - static_cast<f32>(key.z) * pageSize) / cell;
			const u32 cellX = static_cast<u32>(std::clamp(std::floor(u), 0.0f, static_cast<f32>(PAGE_CELLS - 1)));
			const u32 cellZ = static_cast<u32>(std::clamp(std::floor(v), 0.0f, static_cast<f32>(PAGE_CELLS - 1)));
			const f32 tx = std::clamp(u - static_cast<f32>(cellX), 0.0f, 1.0f);
			const f32 tz = std::clamp(v - static_cast<f32>(cellZ), 0.0f, 1.0f);
			const Corners corners = CornersOf(grid, *page, cellX, cellZ);
			out.height = CellHeight(corners.h00, corners.h10, corners.h01, corners.h11, tx, tz);
			out.normal = TriangleNormal(corners, tx + tz > 1.0f, cell);
			out.level = static_cast<u8>(level);
			const u8 value = SurfaceOf(*page, key, cellX, cellZ);
			out.hole = HasSurface(*page, key) && value == NO_LAYER;
			out.layer = value == NO_LAYER ? NO_TERRAIN_LAYER : value;
			return true;
		}
		return false;
	}

	bool RaycastPages(const PageStore& store, const Ray& local, f32 maxDistance, TerrainHit& out) {
		if (!(maxDistance > 0.0f)) {
			return false;
		}
		RayWalk walk(store, local, maxDistance);
		return walk.Run(out);
	}

} // namespace Shalltear::TerrainImpl
