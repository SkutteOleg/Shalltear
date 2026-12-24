#include "Graphics/ShadowReuse.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Shalltear::GraphicsInternal {

	namespace {

		constexpr u64 IDLE_TILE_FRAMES = 120;
		constexpr size_t CROWD = 128;
		constexpr size_t CASTERS_PER_CHANGE = 16;
		constexpr u32 WORTHWHILE_USES = 4;
		constexpr u32 LONGEST_REST = 31;

		bool TryRepair(ShadowTile& tile, const CasterChange& change) {
			const AABB& bounds = change.bounds;
			if (!bounds.IsValid() || change.looseBounds) {
				return false;
			}
			const f32 half = 0.5f * static_cast<f32>(tile.rect.size.x);
			Vec2 low(std::numeric_limits<f32>::max());
			Vec2 high(-std::numeric_limits<f32>::max());
			for (u32 corner = 0; corner < 8; ++corner) {
				const Vec3 point((corner & 1u) != 0 ? bounds.max.x : bounds.min.x, (corner & 2u) != 0 ? bounds.max.y : bounds.min.y,
								 (corner & 4u) != 0 ? bounds.max.z : bounds.min.z);
				const Vec4 clip = tile.viewProjection * Vec4(point, 1.0f);
				if (!(clip.w > 1e-3f)) {
					return false;
				}
				const Vec2 texel(half + half * clip.x / clip.w, half - half * clip.y / clip.w);
				low = Vec2(std::min(low.x, texel.x), std::min(low.y, texel.y));
				high = Vec2(std::max(high.x, texel.x), std::max(high.y, texel.y));
			}
			const f32 side = 2.0f * half;
			auto inside = [side](f32 texel) { return static_cast<i32>(std::clamp(texel, 0.0f, side)); };
			Vec2I from(inside(std::floor(low.x) - 1.0f), inside(std::floor(low.y) - 1.0f));
			Vec2I to(inside(std::ceil(high.x) + 1.0f), inside(std::ceil(high.y) + 1.0f));
			if (from.x >= to.x || from.y >= to.y) {
				return true;
			}
			if (tile.repair.size.x > 0) {
				from = Vec2I(std::min(from.x, tile.repair.Left()), std::min(from.y, tile.repair.Top()));
				to = Vec2I(std::max(to.x, tile.repair.Right()), std::max(to.y, tile.repair.Bottom()));
			}
			tile.repair = RectI(from, to - from);
			return 4ll * tile.repair.size.x * tile.repair.size.y <= static_cast<i64>(tile.rect.size.x) * tile.rect.size.y;
		}

		bool _reuse = true;

	} // anonymous namespace

	void SetShadowMapReuse(bool enabled) {
		_reuse = enabled;
	}

	bool ReusesShadowMaps() {
		return _reuse;
	}

	void KeyMixer::AddBytes(std::span<const u8> bytes) {
		KeyMixer second;
		size_t at = 0;
		for (; at + 2 * sizeof(u64) <= bytes.size(); at += 2 * sizeof(u64)) {
			u64 words[2];
			std::memcpy(words, bytes.data() + at, sizeof(words));
			Add(words[0]);
			second.Add(words[1]);
		}
		u64 rest[2] = {};
		std::memcpy(rest, bytes.data() + at, bytes.size() - at);
		Add(rest[0]);
		second.Add(rest[1]);
		Add(second._hash);
		Add(bytes.size());
	}

	void CasterTracker::Changed(const TrackedCaster& caster) {
		if (caster.key != 0) {
			_changes.push_back({caster.bounds, caster.maps, caster.looseBounds});
		}
	}

	void CasterTracker::Compare(Vector<TrackedCaster>& before, Vector<TrackedCaster>& after) {
		_moved.clear();
		_movedSlots.clear();
		const size_t shared = std::min(before.size(), after.size());
		bool shifted = before.size() != after.size();
		for (size_t slot = 0; slot < shared && !shifted; ++slot) {
			shifted = before[slot].id != after[slot].id && before[slot].id != 0 && after[slot].id != 0;
		}
		for (size_t slot = 0; slot < shared; ++slot) {
			const TrackedCaster& was = before[slot];
			const TrackedCaster& is = after[slot];
			if (was.id != is.id && shifted) {
				_movedSlots.push_back(static_cast<u32>(slot));
				if (was.key != 0) {
					_moved[was.id] = static_cast<u32>(slot);
				}
			} else if (was.key != is.key) {
				Changed(was);
				Changed(is);
			}
		}
		for (size_t slot = shared; slot < before.size(); ++slot) {
			if (before[slot].key != 0) {
				_moved[before[slot].id] = static_cast<u32>(slot);
			}
		}
		for (size_t slot = shared; slot < after.size(); ++slot) {
			_movedSlots.push_back(static_cast<u32>(slot));
		}
		for (u32 slot : _movedSlots) {
			const TrackedCaster& is = after[slot];
			const auto was = _moved.find(is.id);
			if (was == _moved.end()) {
				Changed(is);
				continue;
			}
			if (before[was->second].key != is.key) {
				Changed(before[was->second]);
				Changed(is);
			}
			_moved.erase(was);
		}
		for (const auto& [id, slot] : _moved) {
			Changed(before[slot]);
		}
		before.swap(after);
	}

	void CasterTracker::End() {
		_changes.clear();
		for (u32 list = 0; list < static_cast<u32>(CasterList::Count); ++list) {
			if (_tracked == 0) {
				_before[list].casters.swap(_after[list].casters);
			} else {
				Compare(_before[list].casters, _after[list].casters);
			}
		}
		_tracked = std::min(_tracked + 1, 2u);
	}

	bool CasterTracker::Crowded() const {
		size_t slots = 0;
		for (const Slots& list : _before) {
			slots += list.casters.size();
		}
		return _changes.size() > std::max(CROWD, slots / CASTERS_PER_CHANGE);
	}

	void ReuseBackoff::Used() {
		if (++uses >= WORTHWHILE_USES) {
			wait = 0;
		}
	}

	bool ReuseBackoff::Worthwhile() const {
		return uses >= WORTHWHILE_USES;
	}

	void ReuseBackoff::Rest() {
		rest = wait;
		wait = std::min(wait * 2 + 1, LONGEST_REST);
	}

	ShadowTile* ShadowTiles::Find(u64 owner, u64 light, u32 face) {
		for (ShadowTile& tile : _tiles) {
			if (tile.light == light && tile.face == face && tile.owner == owner) {
				return &tile;
			}
		}
		return nullptr;
	}

	bool ShadowTiles::TryPlace(ShadowAtlasAllocator& allocator, u32 atlasSize, u64 owner, u64 frame, std::span<ShadowTileRequest> requests, Claims claims) {
		allocator.Reset(atlasSize);
		for (ShadowTileRequest& request : requests) {
			request.rect = {};
			const ShadowTile* tile = claims != Claims::Nothing ? Find(owner, request.light, request.face) : nullptr;
			if (tile && tile->rect.size.x == static_cast<i32>(request.size) && allocator.Claim(tile->rect)) {
				request.rect = tile->rect;
			}
		}
		for (const ShadowTile& tile : _tiles) {
			const bool wanted = tile.current || tile.frame == frame;
			const bool recent = tile.current && tile.frame + 1 >= frame;
			if (!tile.requested && ((claims == Claims::AllTiles && wanted) || (claims == Claims::RecentTiles && recent))) {
				allocator.Claim(tile.rect);
			}
		}
		for (ShadowTileRequest& request : requests) {
			if (request.rect.size.x > 0) {
				continue;
			}
			request.rect = allocator.Allocate(request.size);
			if (request.rect.size.x <= 0) {
				return false;
			}
		}
		return true;
	}

	bool ShadowTiles::Place(ShadowAtlasAllocator& allocator, u32 atlasSize, u64 owner, u64 frame, std::span<ShadowTileRequest> requests) {
		std::erase_if(_tiles, [frame](const ShadowTile& tile) { return tile.frame + (tile.current ? IDLE_TILE_FRAMES : 1) < frame; });
		for (ShadowTile& tile : _tiles) {
			tile.requested = false;
		}
		for (const ShadowTileRequest& request : requests) {
			if (ShadowTile* tile = Find(owner, request.light, request.face)) {
				tile->requested = true;
			}
		}

		bool placed = false;
		for (u32 claims = 0; !placed && claims < static_cast<u32>(Claims::Count); ++claims) {
			placed = TryPlace(allocator, atlasSize, owner, frame, requests, static_cast<Claims>(claims));
		}
		if (!placed) {
			return false;
		}

		std::erase_if(_tiles, [owner, requests](const ShadowTile& tile) {
			for (const ShadowTileRequest& request : requests) {
				const bool same = tile.owner == owner && tile.light == request.light && tile.face == request.face;
				if (same ? tile.rect != request.rect : tile.rect.Intersects(request.rect)) {
					return true;
				}
			}
			return false;
		});
		for (const ShadowTileRequest& request : requests) {
			ShadowTile* tile = Find(owner, request.light, request.face);
			if (!tile) {
				tile = &_tiles.emplace_back();
				tile->rect = request.rect;
				tile->owner = owner;
				tile->light = request.light;
				tile->face = request.face;
			}
			tile->frame = frame;
		}
		return true;
	}

	void ShadowTiles::AddReaches(u64 owner, Vector<Sphere>& out) const {
		for (const ShadowTile& tile : _tiles) {
			if (tile.owner == owner && tile.current && std::none_of(out.begin(), out.end(), [&tile](const Sphere& reach) {
					return reach.center == tile.reach.center && reach.radius == tile.reach.radius;
				})) {
				out.push_back(tile.reach);
			}
		}
	}

	void ShadowTiles::Invalidate(u64 owner, std::span<const CasterChange> changes) {
		const ShadowTile* filtered = nullptr;
		for (ShadowTile& tile : _tiles) {
			if (tile.owner != owner || tile.key == 0) {
				continue;
			}
			if (!filtered || filtered->reach.center != tile.reach.center || filtered->reach.radius != tile.reach.radius) {
				filtered = &tile;
				_near.clear();
				for (const CasterChange& change : changes) {
					if ((change.maps & LAMP_MAPS) != 0 && (!change.bounds.IsValid() || change.bounds.Intersects(tile.reach))) {
						_near.push_back(change);
					}
				}
			}
			if (!tile.current) {
				tile.repair = {};
			}
			const Frustum map = Frustum::FromMatrix(tile.viewProjection);
			const bool changed = std::any_of(_near.begin(), _near.end(), [&](const CasterChange& change) {
				return (!change.bounds.IsValid() || map.Intersects(change.bounds)) && !TryRepair(tile, change);
			});
			if (changed && tile.current && !tile.Worthwhile()) {
				tile.Rest();
			}
			tile.touched = changed || tile.rest > 0;
			if (!changed && tile.rest > 0) {
				--tile.rest;
			}
			tile.current = tile.current && !changed;
		}
	}

	void ShadowTiles::InvalidateAll(u64 owner) {
		for (ShadowTile& tile : _tiles) {
			if (tile.owner == owner) {
				tile.current = false;
				tile.touched = true;
			}
		}
	}

	bool ShadowTiles::AnyCurrent() const {
		return std::any_of(_tiles.begin(), _tiles.end(), [](const ShadowTile& tile) { return tile.current; });
	}

	CullVolume MapCasters(const Mat4& viewProjection, const RectI& rect, u32 resolution) {
		const f32 side = static_cast<f32>(resolution);
		const Vec2 scale(side / static_cast<f32>(rect.size.x), side / static_cast<f32>(rect.size.y));
		Mat4 crop = Mat4::Identity();
		crop(0, 0) = scale.x;
		crop(0, 3) = (1.0f - static_cast<f32>(rect.Left() + rect.Right()) / side) * scale.x;
		crop(1, 1) = scale.y;
		crop(1, 3) = (static_cast<f32>(rect.Top() + rect.Bottom()) / side - 1.0f) * scale.y;
		CullVolume volume(Frustum::FromMatrix(crop * viewProjection));
		volume.partial = true;
		return volume;
	}

	void SunChanges::Add(const AABB& bounds) {
		if (!bounds.IsValid()) {
			_unbounded = true;
			return;
		}
		const Vec3 center = bounds.Center();
		const Vec3 extents = bounds.Extents();
		auto along = [&](const Vec3& axis) {
			const f32 middle = Vec3::Dot(axis, center);
			const f32 half = std::abs(axis.x) * extents.x + std::abs(axis.y) * extents.y + std::abs(axis.z) * extents.z;
			return Vec2(middle - half, middle + half);
		};
		const Vec2 x = along(_right);
		const Vec2 y = along(_up);
		if (!std::isfinite(x.x + x.y + y.x + y.y)) {
			_unbounded = true;
			return;
		}
		Span added{Vec2(x.x, y.x), Vec2(x.y, y.y)};
		auto joined = [](const Span& a, const Span& b) {
			return Span{Vec2(std::min(a.low.x, b.low.x), std::min(a.low.y, b.low.y)), Vec2(std::max(a.high.x, b.high.x), std::max(a.high.y, b.high.y))};
		};
		auto area = [](const Span& span) { return (span.high.x - span.low.x) * (span.high.y - span.low.y); };
		for (;;) {
			u32 best = MAX_RECTS;
			f32 least = 0.0f;
			for (u32 i = 0; i < _count; ++i) {
				const f32 growth = area(joined(_rects[i], added)) - area(_rects[i]) - area(added);
				if ((growth <= 0.0f || _count == MAX_RECTS) && (best == MAX_RECTS || growth < least)) {
					best = i;
					least = growth;
				}
			}
			if (best == MAX_RECTS) {
				_rects[_count++] = added;
				return;
			}
			added = joined(_rects[best], added);
			_rects[best] = _rects[--_count];
		}
	}

	RectI SunChanges::InMap(u32 index, const CascadeView& map, u32 resolution, u32 padTexels) const {
		const Span& rect = _rects[index];
		const f32 side = static_cast<f32>(resolution);
		const f32 half = 0.5f * side;
		const f32 pad = static_cast<f32>(padTexels);
		const Vec2 scale(half * map.projection(0, 0), half * map.projection(1, 1));
		const f32 left = half + (rect.low.x + map.view(0, 3)) * scale.x;
		const f32 right = half + (rect.high.x + map.view(0, 3)) * scale.x;
		const f32 top = half - (rect.high.y + map.view(1, 3)) * scale.y;
		const f32 bottom = half - (rect.low.y + map.view(1, 3)) * scale.y;
		const Vec2 low(std::clamp(std::floor(left) - pad, 0.0f, side), std::clamp(std::floor(top) - pad, 0.0f, side));
		const Vec2 high(std::clamp(std::ceil(right) + pad, 0.0f, side), std::clamp(std::ceil(bottom) + pad, 0.0f, side));
		if (high.x <= low.x || high.y <= low.y) {
			return RectI();
		}
		return RectI(static_cast<i32>(low.x), static_cast<i32>(low.y), static_cast<i32>(high.x - low.x), static_cast<i32>(high.y - low.y));
	}

	bool SunChanges::Covers(const CascadeView& map, u32 resolution, u32 padTexels, f32 share) const {
		if (_unbounded) {
			return true;
		}
		f32 texels = 0.0f;
		for (u32 i = 0; i < _count; ++i) {
			const RectI rect = InMap(i, map, resolution, padTexels);
			texels += static_cast<f32>(rect.size.x) * static_cast<f32>(rect.size.y);
		}
		return texels > share * static_cast<f32>(resolution) * static_cast<f32>(resolution);
	}

	CullVolume SunChanges::Casters(u32 index, f32 pad) const {
		const Span& rect = _rects[index];
		CullVolume volume;
		volume.partial = true;
		volume.planes[volume.planeCount++] = Plane(_right, pad - rect.low.x);
		volume.planes[volume.planeCount++] = Plane(-_right, pad + rect.high.x);
		volume.planes[volume.planeCount++] = Plane(_up, pad - rect.low.y);
		volume.planes[volume.planeCount++] = Plane(-_up, pad + rect.high.y);
		return volume;
	}

	void KeptCascade::Drawn(const CascadeView& drawnView, const CullVolume& drawnCasters, const Wanted& wanted, CascadeStep step) {
		view = drawnView;
		casters = drawnCasters;
		settings = wanted.settings;
		cut = step == CascadeStep::Whole ? 0 : wanted.cut;
		uses = 0;
		current = false;
	}

	void KeptCascade::Recut(const CullVolume& drawnCasters, const Wanted& wanted) {
		casters = drawnCasters;
		cut = cut == wanted.cut ? cut : ~0ull - 1;
		uses = 0;
	}

	void KeptCascade::Forget() {
		current = false;
		calm = false;
		rest = 0;
		wait = 0;
	}

	CascadeStep KeptCascade::Next(const Wanted& wanted) {
		if (rest > 0) {
			--rest;
			return CascadeStep::Cut;
		}
		const bool whole = cut == 0;
		const bool same = current && settings == wanted.settings;
		if (same && (whole ? wanted.room >= 0.0f : cut == wanted.cut)) {
			Used();
			// cascades shouldn't all run out in 1 frame
			const bool ending = Worthwhile() && (whole ? wanted.room * 4.0f < wanted.newRoom : calm && wanted.newRoom > 0.0f);
			return ending && wanted.mayDrawWhole ? CascadeStep::Whole : CascadeStep::Keep;
		}
		if (!calm) {
			return CascadeStep::Cut;
		}
		const f32 moved = wanted.newRoom - wanted.room;
		const bool lasts = wanted.newRoom > 0.0f && (whole ? Worthwhile() : moved * static_cast<f32>(WORTHWHILE_USES) <= wanted.newRoom);
		if (!lasts) {
			Rest();
		}
		return lasts && wanted.mayDrawWhole ? CascadeStep::Whole : CascadeStep::Cut;
	}

	void KeptCascade::Compared(bool calmNow) {
		// rare changes shouldn't end reuse
		calm = calmNow || (calm && Worthwhile());
		if (!calm) {
			Rest();
		}
	}

	bool SharesGrid(const CascadeView& a, const CascadeView& b) {
		return a.worldTexelSize == b.worldTexelSize && a.view.GetRow(0).XYZ() == b.view.GetRow(0).XYZ() && a.view.GetRow(1).XYZ() == b.view.GetRow(1).XYZ();
	}

	Vec3 SteadySunDirection(const Vec3& last, const Vec3& direction, u32 tileResolution) {
		const f32 limit = 0.5f / static_cast<f32>(std::max(tileResolution, 1u));
		return last != Vec3::Zero() && Vec3::DistanceSquared(last, direction) < limit * limit ? last : direction;
	}

} // namespace Shalltear::GraphicsInternal
