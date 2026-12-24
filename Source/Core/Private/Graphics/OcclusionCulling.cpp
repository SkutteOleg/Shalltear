#include "Graphics/OcclusionCulling.h"

#include "Shalltear/Core/Graphics/RHITypes.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace Shalltear::GraphicsInternal {

	namespace {

		constexpr i32 MAX_CELLS = 16384;
		constexpr f32 HUGE_DEPTH = std::numeric_limits<f32>::max();
		constexpr f32 MIN_DEPTH = 1e-4f;
		// gaps opened by camera's move should be under 1 pixel
		constexpr f32 GAP_PIXELS = 1.0f;
		constexpr f32 EDGE_PIXELS = 0.5f;
		constexpr f32 DEPTH_SLACK = 1.0001f;

		// in draws
		constexpr u32 MAP_WORK = 320;
		constexpr u32 MIN_VIEW_WORK = 256;
		constexpr i32 MAX_CREDIT = 1024;
		constexpr u32 TESTS_PER_DRAW = 16;
		constexpr u32 MERGES_PER_DRAW = 8;
		constexpr u32 LONGEST_REST = 63;
		constexpr u32 STILL_FRAMES_AFTER_MOVE = 30;
		constexpr u64 GATHER_INTERVAL = 32;

		bool _culls = true;
		u32 _lastStamp = 0;

		f32 NearDepth(const Mat4& projection) {
			return projection(2, 3) / (1.0f - projection(2, 2));
		}

		u32 WorkOf(u32 draws, u32 runs, u32 triangles) {
			return runs + (draws - std::min(runs, draws)) / MERGES_PER_DRAW + triangles / OcclusionHistory::TRIANGLES_PER_DRAW;
		}

	} // anonymous namespace

	void SetOcclusionCulling(bool enabled) {
		_culls = enabled;
	}

	bool CullsOccluded() {
		return _culls;
	}

	OcclusionCamera PredictCamera(const OcclusionCamera& last, const OcclusionCamera& now, u32 steps) {
		const Mat4 step = now.view * last.view.Inverse();
		OcclusionCamera next = now;
		for (u32 i = 0; i < steps; ++i) {
			next.view = step * next.view;
		}
		const Mat4 world = next.view.Inverse();
		next.position = Vec3(world(0, 3), world(1, 3), world(2, 3));
		return next;
	}

	u32 OcclusionCellPixels(Vec2I extent) {
		i32 cell = 8;
		while (cell < 64 && ((extent.x + cell - 1) / cell) * ((extent.y + cell - 1) / cell) > MAX_CELLS) {
			cell *= 2;
		}
		return static_cast<u32>(cell);
	}

	Vec2I OcclusionCellCount(Vec2I extent) {
		const i32 cell = static_cast<i32>(OcclusionCellPixels(extent));
		return Vec2I((extent.x + cell - 1) / cell, (extent.y + cell - 1) / cell);
	}

	bool OcclusionMap::Supports(const OcclusionCamera& camera) {
		const Mat4& p = camera.projection;
		return camera.extent.x > 0 && camera.extent.y > 0 && p(0, 0) != 0.0f && p(1, 1) != 0.0f && p(2, 3) > 0.0f && p(3, 2) == 1.0f &&
			   p(0, 1) == 0.0f && p(0, 3) == 0.0f && p(1, 0) == 0.0f && p(1, 3) == 0.0f && p(2, 0) == 0.0f && p(2, 1) == 0.0f &&
			   p(3, 0) == 0.0f && p(3, 1) == 0.0f && p(3, 3) == 0.0f;
	}

	void OcclusionMap::Set(const OcclusionCamera& camera, std::span<const OcclusionCell> cells) {
		const Vec2I count = OcclusionCellCount(camera.extent);
		_levelCount = 0;
		if (!Supports(camera) || cells.size() != static_cast<size_t>(count.x) * static_cast<size_t>(count.y)) {
			return;
		}
		_camera = camera;
		const auto roundingOf = [&](u32 row) {
			const Mat4& v = camera.view;
			return static_cast<f32>(static_cast<f64>(v(row, 0)) * camera.position.x + static_cast<f64>(v(row, 1)) * camera.position.y +
									static_cast<f64>(v(row, 2)) * camera.position.z + v(row, 3));
		};
		_rounding = Vec3(roundingOf(0), roundingOf(1), roundingOf(2));
		const Mat4& p = camera.projection;
		const Vec2 half(0.5f * static_cast<f32>(camera.extent.x), 0.5f * static_cast<f32>(camera.extent.y));
		_scale = Vec2(p(0, 0) * half.x, -p(1, 1) * half.y);
		_center = Vec2((1.0f + p(0, 2)) * half.x, (1.0f - p(1, 2)) * half.y);
		_depthA = p(2, 2);
		_depthB = p(2, 3);
		_cell = static_cast<f32>(OcclusionCellPixels(camera.extent));

		u32 total = 0;
		Vec2I size = count;
		while (_levelCount < MAX_LEVELS) {
			_levels[_levelCount++] = Level{total, size.x, size.y};
			total += static_cast<u32>(size.x * size.y);
			if (size.x == 1 && size.y == 1) {
				break;
			}
			size = Vec2I((size.x + 1) / 2, (size.y + 1) / 2);
		}
		_cells.resize(total);
		std::memcpy(_cells.data(), cells.data(), cells.size_bytes());
		_coarseStale = true;
	}

	void OcclusionMap::BuildLevels() {
		for (u32 level = 1; level < _levelCount; ++level) {
			const Level& from = _levels[level - 1];
			const Level& to = _levels[level];
			for (i32 y = 0; y < to.height; ++y) {
				const OcclusionCell* above = _cells.data() + from.first + static_cast<size_t>(2 * y) * from.width;
				const OcclusionCell* below = 2 * y + 1 < from.height ? above + from.width : above;
				OcclusionCell* out = _cells.data() + to.first + static_cast<size_t>(y) * to.width;
				for (i32 x = 0; x < to.width; ++x) {
					const i32 left = 2 * x;
					const i32 right = std::min(left + 1, from.width - 1);
					const OcclusionCell& a = above[left];
					const OcclusionCell& b = above[right];
					const OcclusionCell& c = below[left];
					const OcclusionCell& d = below[right];
					out[x].farthest = std::min(std::min(a.farthest, b.farthest), std::min(c.farthest, d.farthest));
					out[x].nearest = std::max(std::max(a.nearest, b.nearest), std::max(c.nearest, d.nearest));
					out[x].step = std::max(std::max(a.step, b.step), std::max(c.step, d.step));
				}
			}
		}
		_coarseStale = false;
	}

	bool OcclusionMap::Project(const AABB& bounds, Span& out) const {
		const Mat4& view = _camera.view;
		const Vec3 size = bounds.max - bounds.min;
		const Vec3 base = view.TransformVector(bounds.min - _camera.position) + _rounding;
		const Vec3 right = view.TransformVector(Vec3(size.x, 0.0f, 0.0f));
		const Vec3 up = view.TransformVector(Vec3(0.0f, size.y, 0.0f));
		const Vec3 forward = view.TransformVector(Vec3(0.0f, 0.0f, size.z));
		f32 x[8];
		f32 y[8];
		f32 z[8];
		for (u32 i = 0; i < 8; ++i) {
			const f32 a = static_cast<f32>(i & 1u);
			const f32 b = static_cast<f32>((i >> 1) & 1u);
			const f32 c = static_cast<f32>((i >> 2) & 1u);
			x[i] = base.x + a * right.x + b * up.x + c * forward.x;
			y[i] = base.y + a * right.y + b * up.y + c * forward.y;
			z[i] = base.z + a * right.z + b * up.z + c * forward.z;
		}
		f32 lowest = z[0];
		for (u32 i = 1; i < 8; ++i) {
			lowest = std::min(lowest, z[i]);
		}
		if (!(lowest > MIN_DEPTH)) {
			return false;
		}
		for (u32 i = 0; i < 8; ++i) {
			z[i] = 1.0f / z[i];
			x[i] = _scale.x * x[i] * z[i];
			y[i] = _scale.y * y[i] * z[i];
		}
		out.low = Vec2(x[0], y[0]);
		out.high = out.low;
		out.nearest = z[0];
		out.farthest = z[0];
		for (u32 i = 1; i < 8; ++i) {
			out.low = Vec2(std::min(out.low.x, x[i]), std::min(out.low.y, y[i]));
			out.high = Vec2(std::max(out.high.x, x[i]), std::max(out.high.y, y[i]));
			out.nearest = std::max(out.nearest, z[i]);
			out.farthest = std::min(out.farthest, z[i]);
		}
		return true;
	}

	bool OcclusionMap::Read(Vec2 low, Vec2 high, bool mayCut, OcclusionCell& out) const {
		low += _center;
		high += _center;
		const Vec2 last(static_cast<f32>(_camera.extent.x), static_cast<f32>(_camera.extent.y));
		if (!(low.x >= 0.0f && low.y >= 0.0f && high.x <= last.x && high.y <= last.y)) {
			if (!mayCut || !(high.x > 0.0f && high.y > 0.0f && low.x < last.x && low.y < last.y)) {
				return false;
			}
			low = Vec2(std::max(low.x, 0.0f), std::max(low.y, 0.0f));
			high = Vec2(std::min(high.x, last.x), std::min(high.y, last.y));
		}
		const Level& fine = _levels[0];
		i32 x0 = static_cast<i32>(low.x / _cell);
		i32 y0 = static_cast<i32>(low.y / _cell);
		i32 x1 = std::min(static_cast<i32>(high.x / _cell), fine.width - 1);
		i32 y1 = std::min(static_cast<i32>(high.y / _cell), fine.height - 1);
		u32 index = 0;
		while (x1 - x0 > 3 || y1 - y0 > 3) {
			x0 >>= 1;
			y0 >>= 1;
			x1 >>= 1;
			y1 >>= 1;
			++index;
		}
		const Level& level = _levels[index];
		out = OcclusionCell{HUGE_DEPTH, -HUGE_DEPTH, 0.0f};
		for (i32 y = y0; y <= y1; ++y) {
			const OcclusionCell* row = _cells.data() + level.first + static_cast<size_t>(y) * level.width;
			for (i32 x = x0; x <= x1; ++x) {
				out.farthest = std::min(out.farthest, row[x].farthest);
				out.nearest = std::max(out.nearest, row[x].nearest);
				out.step = std::max(out.step, row[x].step);
			}
		}
		return true;
	}

	void OcclusionMap::Remove(const AABB& bounds) {
		if (_levelCount == 0) {
			return;
		}
		const Level& fine = _levels[0];
		Vec2I low(0, 0);
		Vec2I high(fine.width - 1, fine.height - 1);
		f32 nearest = HUGE_DEPTH;
		f32 farthest = -HUGE_DEPTH;
		Span span;
		if (bounds.IsValid() && Project(bounds, span)) {
			const auto cellOf = [&](f32 pixel, f32 center, i32 count) {
				return static_cast<i32>(std::clamp(std::floor((pixel + center) / _cell), -1.0f, static_cast<f32>(count)));
			};
			low = Vec2I(std::max(cellOf(span.low.x - 1.0f, _center.x, fine.width), 0), std::max(cellOf(span.low.y - 1.0f, _center.y, fine.height), 0));
			high = Vec2I(std::min(cellOf(span.high.x + 1.0f, _center.x, fine.width), fine.width - 1),
						 std::min(cellOf(span.high.y + 1.0f, _center.y, fine.height), fine.height - 1));
			nearest = _depthA + _depthB * span.nearest * DEPTH_SLACK;
			farthest = _depthA + _depthB * span.farthest / DEPTH_SLACK;
		}
		for (i32 y = low.y; y <= high.y; ++y) {
			OcclusionCell* row = _cells.data() + static_cast<size_t>(y) * fine.width;
			for (i32 x = low.x; x <= high.x; ++x) {
				if (row[x].farthest <= nearest && row[x].nearest >= farthest) {
					row[x].farthest = -HUGE_DEPTH;
					row[x].step = HUGE_DEPTH;
					_coarseStale = true;
				}
			}
		}
	}

	void OcclusionMap::LookFrom(const OcclusionCamera& camera) {
		if (_levelCount == 0) {
			return;
		}
		if (_coarseStale) {
			BuildLevels();
		}
		const Mat4& p = camera.projection;
		_moved = !(camera == _camera);
		_pad = (_moved ? 1.0f : 1.0f / 16.0f) + (camera.samples > 1 ? 0.5f : 0.0f);
		_move = _camera.view.TransformVector(camera.position - _camera.position);

		const Vec2 last(static_cast<f32>(_camera.extent.x), static_cast<f32>(_camera.extent.y));
		const Vec2 side(std::max(std::abs(_center.x), std::abs(last.x - _center.x)), std::max(std::abs(_center.y), std::abs(last.y - _center.y)));
		const Vec2 parallax(std::abs(_scale.x * _move.x) + side.x * std::abs(_move.z), std::abs(_scale.y * _move.y) + side.y * std::abs(_move.z));
		const f32 pixels = parallax.Length();
		_maxStep = pixels > 0.0f ? GAP_PIXELS * _depthB / pixels : HUGE_DEPTH;

		const Vec2 tangent((1.0f + std::abs(p(0, 2))) / std::abs(p(0, 0)), (1.0f + std::abs(p(1, 2))) / std::abs(p(1, 1)));
		const f32 corner = std::sqrt(1.0f + tangent.x * tangent.x + tangent.y * tangent.y);
		_maxNearest = _depthA + _depthB / (_move.Length() + NearDepth(p) * corner);

		// corner ray of new view = _move + s * direction (s = view depth)
		const Mat4 toMap = _camera.view * camera.view.Inverse();
		f32 inside = 0.0f;
		f32 deepest = 0.0f;
		for (u32 i = 0; i < 4; ++i) {
			const Vec3 direction = toMap.TransformVector(Vec3(((i & 1u) != 0 ? 1.0f : -1.0f) / p(0, 0) - p(0, 2) / p(0, 0),
															  ((i & 2u) != 0 ? 1.0f : -1.0f) / p(1, 1) - p(1, 2) / p(1, 1), 1.0f));
			deepest = std::max(deepest, direction.z);
			const auto edges = [&](const Vec3& v, f32 out[4]) {
				out[0] = _scale.x * v.x + (_center.x + EDGE_PIXELS) * v.z;
				out[1] = (last.x + EDGE_PIXELS - _center.x) * v.z - _scale.x * v.x;
				out[2] = _scale.y * v.y + (_center.y + EDGE_PIXELS) * v.z;
				out[3] = (last.y + EDGE_PIXELS - _center.y) * v.z - _scale.y * v.y;
			};
			f32 at[4];
			f32 per[4];
			edges(_move, at);
			edges(direction, per);
			for (u32 edge = 0; edge < 4; ++edge) {
				if (at[edge] < 0.0f || per[edge] < 0.0f) {
					inside = per[edge] > 0.0f ? std::max(inside, -at[edge] / per[edge]) : HUGE_DEPTH;
				}
			}
		}
		const f32 cut = inside < HUGE_DEPTH ? _move.z + inside * deepest : HUGE_DEPTH;
		_maxCut = cut > 0.0f ? 1.0f / cut : HUGE_DEPTH;
	}

	bool OcclusionMap::Hides(const AABB& bounds) const {
		Span span;
		OcclusionCell reach;
		if (_levelCount == 0 || !bounds.IsValid() || !Project(bounds, span)) {
			return false;
		}
		const Vec2 pad(_pad, _pad);
		if (!Read(span.low - pad, span.high + pad, span.nearest <= _maxCut, reach) ||
			!(reach.farthest - _depthA > _depthB * span.nearest * DEPTH_SLACK)) {
			return false;
		}
		if (!_moved) {
			return true;
		}
		const f32 ahead = 1.0f - _move.z * (_move.z > 0.0f ? span.nearest : span.farthest);
		if (!(ahead > 0.0f)) {
			return false;
		}
		// lines from object to new camera must cross a surface without gaps
		for (u32 pass = 0; pass < 3; ++pass) {
			if (reach.step > _maxStep || reach.nearest > _maxNearest) {
				return false;
			}
			const f32 surface = (reach.nearest - _depthA) / _depthB;
			const f32 along = (surface - span.farthest) / ahead;
			const Vec2 low = span.low + Vec2(std::min((_scale.x * _move.x - span.low.x * _move.z) * along, 0.0f),
											 std::min((_scale.y * _move.y - span.low.y * _move.z) * along, 0.0f));
			const Vec2 high = span.high + Vec2(std::max((_scale.x * _move.x - span.high.x * _move.z) * along, 0.0f),
											   std::max((_scale.y * _move.y - span.high.y * _move.z) * along, 0.0f));
			OcclusionCell swept;
			if (!Read(low - pad, high + pad, surface <= _maxCut, swept)) {
				return false;
			}
			if (swept.nearest <= reach.nearest) {
				return swept.step <= _maxStep;
			}
			reach.nearest = swept.nearest;
			reach.step = swept.step;
		}
		return false;
	}

	void DrawRuns::Merge(const DrawRuns& other) {
		for (u32 word = 0; word < WORDS; ++word) {
			_bits[word] |= other._bits[word];
		}
	}

	u32 DrawRuns::Count() const {
		constexpr u32 BITS = WORDS * 64;
		u32 unused = 0;
		for (const u64 word : _bits) {
			unused += static_cast<u32>(std::popcount(~word));
		}
		return static_cast<u32>(std::lround(static_cast<f32>(BITS) * std::log(static_cast<f32>(BITS) / static_cast<f32>(std::max(unused, 1u)))));
	}

	bool OcclusionHistory::Begin(u64 frame, const OcclusionCamera& camera) {
		if (!OcclusionMap::Supports(camera)) {
			Clear();
			return false;
		}
		UpdateCredit();
		const bool still = camera == _camera;
		// maps read FRAMES_IN_FLIGHT later at best
		_nextCamera = still ? camera : PredictCamera(_camera, camera, frame - _frame < RHI::FRAMES_IN_FLIGHT ? RHI::FRAMES_IN_FLIGHT : 1);
		_camera = camera;
		_frame = frame;
		_launched = false;
		_prepared = false;
		_active = _rest == 0 && _results.passes * WorkOf(_results.draws, _results.runs, _results.triangles) >= MIN_VIEW_WORK;
		_wantsCandidates = _active && (!still || _newestIncomplete || frame % GATHER_INTERVAL == 0);
		return true;
	}

	void OcclusionHistory::UpdateCredit() {
		if (_rest > 0) {
			--_rest;
			return;
		}
		if (_prepared) {
			u32 cost = _results.tested / TESTS_PER_DRAW;
			if (_launched) {
				cost += MAP_WORK;
				for (const OccluderState& pick : _picks) {
					cost += pick.work;
				}
			}
			const u32 saved = _results.passes * WorkOf(_results.hiddenDraws, _results.hiddenRuns, _results.hiddenTriangles);
			_credit = std::min(_credit + static_cast<i32>(saved) - static_cast<i32>(cost), MAX_CREDIT);
		}
		if (_credit == MAX_CREDIT) {
			_wait = 0;
		} else if (_credit < 0) {
			_wait = std::min(_wait * 2 + 1, LONGEST_REST);
			_rest = _wait;
			Clear();
		}
	}

	u32 OcclusionHistory::FindLanded() const {
		u32 oldest = FLIGHTS;
		for (u32 index = 0; index < FLIGHTS; ++index) {
			if (_flights[index].inUse && _flights[index].frame + RHI::FRAMES_IN_FLIGHT <= _frame &&
				(oldest == FLIGHTS || _flights[index].frame < _flights[oldest].frame)) {
				oldest = index;
			}
		}
		return oldest;
	}

	void OcclusionHistory::Land(u32 index, std::span<const OcclusionCell> cells) {
		Flight& flight = _flights[index];
		const u32 bit = 1u << index;
		const bool arrived = !cells.empty();
		if (arrived) {
			_map.Set(flight.camera, cells);
			for (const AABB& bounds : flight.removed) {
				_map.Remove(bounds);
			}
		}
		if (!arrived) {
			_credit = -1;
		}
		for (Occluder& occluder : _occluders) {
			const bool drawn = (occluder.maps & bit) != 0;
			occluder.maps &= ~bit;
			if (arrived) {
				occluder.maps = drawn ? occluder.maps | MAP_BIT : occluder.maps & ~MAP_BIT;
			}
		}
		if (_newestMap == bit) {
			_newestMap = arrived ? MAP_BIT : 0;
			_newestIncomplete = _newestIncomplete || !arrived;
		}
		flight.inUse = false;
		flight.removed.clear();
	}

	void OcclusionHistory::Compare(Occluder& occluder, const OccluderState& now) {
		if (now.key != 0 && now.key == occluder.state.key) {
			++occluder.stillFrames;
			occluder.state.index = now.index;
			return;
		}
		if (occluder.maps != 0) {
			if ((occluder.maps & MAP_BIT) != 0) {
				_map.Remove(occluder.state.bounds);
			}
			for (u32 index = 0; index < FLIGHTS; ++index) {
				if ((occluder.maps & (1u << index)) != 0) {
					_flights[index].removed.push_back(occluder.state.bounds);
				}
			}
			_newestIncomplete = true;
		}
		occluder.state = now;
		occluder.maps = 0;
		occluder.stillFrames = 0;
		occluder.moved = true;
	}

	bool OcclusionHistory::BeginLaunch() {
		_picks.clear();
		if (!_active || _candidates.empty()) {
			return false;
		}
		_anyNew = false;
		for (Occluder& occluder : _occluders) {
			occluder.picked = false;
			occluder.wanted = false;
		}
		return true;
	}

	bool OcclusionHistory::PickKnown(u64 id) {
		const auto found = std::find_if(_occluders.begin(), _occluders.end(), [&](const Occluder& occluder) { return occluder.id == id; });
		if (found == _occluders.end()) {
			return false;
		}
		found->wanted = true;
		if (found->state.key != 0 && found->stillFrames >= (found->moved ? STILL_FRAMES_AFTER_MOVE : 1)) {
			found->picked = true;
			_picks.push_back(found->state);
			_newestIncomplete = _newestIncomplete || (found->maps & _newestMap) == 0;
		} else {
			_anyNew = _anyNew || !found->moved;
		}
		return true;
	}

	void OcclusionHistory::AddOccluder(u64 id, const OccluderState& state) {
		Occluder& occluder = _occluders.emplace_back();
		occluder.id = id;
		occluder.state = state;
		occluder.wanted = true;
		_anyNew = true;
	}

	u32 OcclusionHistory::EndLaunch() {
		_candidates.clear();
		std::erase_if(_occluders, [](const Occluder& occluder) { return occluder.maps == 0 && !occluder.wanted; });
		u32 index = 0;
		while (index < FLIGHTS && _flights[index].inUse) {
			++index;
		}
		if (_picks.empty() || index == FLIGHTS || (!_newestIncomplete && _newestCamera == _nextCamera)) {
			_newestIncomplete = _newestIncomplete || _anyNew;
			return FLIGHTS;
		}
		Flight& flight = _flights[index];
		flight.inUse = true;
		flight.frame = _frame;
		flight.stamp = ++_lastStamp;
		flight.camera = _nextCamera;
		for (Occluder& occluder : _occluders) {
			if (occluder.picked) {
				occluder.maps |= 1u << index;
			}
		}
		_newestCamera = _nextCamera;
		_newestMap = 1u << index;
		_newestIncomplete = _anyNew;
		_launched = true;
		return index;
	}

	const OcclusionMap* OcclusionHistory::PrepareMap() {
		if (!_active || !_map.IsSet()) {
			return nullptr;
		}
		_map.LookFrom(_camera);
		_prepared = true;
		return &_map;
	}

	void OcclusionHistory::Clear() {
		for (Flight& flight : _flights) {
			flight.inUse = false;
			flight.removed.clear();
		}
		_map.Clear();
		_occluders.clear();
		_candidates.clear();
		_picks.clear();
		_newestMap = 0;
		_newestIncomplete = true;
		_anyNew = false;
		_active = false;
		_prepared = false;
		_credit = 0;
	}

} // namespace Shalltear::GraphicsInternal
