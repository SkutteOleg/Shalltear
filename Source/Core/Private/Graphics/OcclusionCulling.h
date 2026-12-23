#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::GraphicsInternal {

	struct OcclusionCamera {
		Mat4 view = Mat4::Identity();
		Mat4 projection = Mat4::Identity();
		Vec3 position{};
		Vec2I extent{};
		// of view (map drawn with 1)
		u32 samples = 1;

		bool operator==(const OcclusionCamera&) const = default;
	};

	SHALLTEAR_CORE_API OcclusionCamera PredictCamera(const OcclusionCamera& last, const OcclusionCamera& now, u32 steps);

	// must match OccluderCells.hlsl, depths as drawn (reverse Z)
	struct OcclusionCell {
		f32 farthest = 0.0f;
		f32 nearest = 0.0f;
		// spread of neighbor depth differences (0 on a plane)
		f32 step = 0.0f;
	};

	SHALLTEAR_CORE_API u32 OcclusionCellPixels(Vec2I extent);
	SHALLTEAR_CORE_API Vec2I OcclusionCellCount(Vec2I extent);

	class SHALLTEAR_CORE_API OcclusionMap {
	public:
		static bool Supports(const OcclusionCamera& camera);

		void Set(const OcclusionCamera& camera, std::span<const OcclusionCell> cells);
		void Clear() { _levelCount = 0; }
		bool IsSet() const { return _levelCount > 0; }

		void Remove(const AABB& bounds);

		void LookFrom(const OcclusionCamera& camera);

		// LookFrom required after Set/Remove
		bool Hides(const AABB& bounds) const;
	private:
		static constexpr u32 MAX_LEVELS = 16;

		struct Level {
			u32 first = 0;
			i32 width = 0;
			i32 height = 0;
		};

		struct Span {
			// pixels from map's center (y down)
			Vec2 low;
			Vec2 high;
			// 1 / view depth
			f32 nearest = 0.0f;
			f32 farthest = 0.0f;
		};

		bool Project(const AABB& bounds, Span& out) const;
		bool Read(Vec2 low, Vec2 high, bool mayCut, OcclusionCell& out) const;
		void BuildLevels();

		OcclusionCamera _camera;
		// view matrix's rounding, a whole damn millimeter 10 km from origin
		Vec3 _rounding;
		Vec2 _scale;
		Vec2 _center;
		// device depth = _depthA + _depthB / view depth
		f32 _depthA = 0.0f;
		f32 _depthB = 1.0f;
		f32 _cell = 8.0f;
		Level _levels[MAX_LEVELS];
		u32 _levelCount = 0;
		bool _coarseStale = false;
		Vector<OcclusionCell> _cells{GetMemoryResource(MemTag::Graphics)};

		bool _moved = false;
		// to new camera, in map's camera space
		Vec3 _move;
		f32 _maxStep = 0.0f;
		f32 _maxNearest = 0.0f;
		// 1 / view depth past which map's edges are out of new view
		f32 _maxCut = 0.0f;
		f32 _pad = 0.0f;
	};

	enum class OcclusionAnswer : u8 {
		None = 0,
		Seen,
		Hidden
	};

	struct OccluderState {
		// must change with depth drawn
		u64 key = 0;
		AABB bounds = AABB::Empty();
		// in draws
		u32 work = 1;
		// valid for 1 frame
		u32 index = 0;
	};

	struct OccluderCandidate {
		f32 size = 0.0f;
		u64 id = 0;
	};

	// 1 key per merged call (counts estimated)
	class SHALLTEAR_CORE_API DrawRuns {
	public:
		void Add(u64 key) { _bits[key >> 58] |= 1ull << ((key >> 52) & 63); }
		void Merge(const DrawRuns& other);
		u32 Count() const;
	private:
		static constexpr u32 WORDS = 64;

		u64 _bits[WORDS] = {};
	};

	class SHALLTEAR_CORE_API OcclusionHistory {
	public:
		static constexpr u32 FLIGHTS = 4;
		static constexpr u32 MAX_OCCLUDERS = 16;
		static constexpr u32 TRIANGLES_PER_DRAW = 4096;

		struct Flight {
			bool inUse = false;
			u64 frame = 0;
			u32 stamp = 0;
			OcclusionCamera camera;
			Vector<AABB> removed{GetMemoryResource(MemTag::Graphics)};
		};

		struct Results {
			u32 tested = 0;
			u32 hidden = 0;
			u32 draws = 0;
			u32 hiddenDraws = 0;
			u32 runs = 0;
			u32 hiddenRuns = 0;
			u32 triangles = 0;
			u32 hiddenTriangles = 0;
			u32 passes = 1;
		};

		// once per drawn frame
		bool Begin(u64 frame, const OcclusionCamera& camera);

		// FLIGHTS when none
		u32 FindLanded() const;
		const Flight& GetFlight(u32 index) const { return _flights[index]; }
		// empty cells = lost map
		void Land(u32 index, std::span<const OcclusionCell> cells);

		// find(u64 id, OccluderState& out), false when not drawn
		template <typename Find>
		void Check(Find&& find) {
			for (Occluder& occluder : _occluders) {
				OccluderState now;
				Compare(occluder, find(occluder.id, now) ? now : OccluderState{});
			}
		}

		// flight for GetPicks, FLIGHTS when none
		template <typename Find>
		u32 Launch(Find&& find) {
			if (!BeginLaunch()) {
				return FLIGHTS;
			}
			for (const OccluderCandidate& candidate : _candidates) {
				OccluderState now;
				if (!PickKnown(candidate.id) && find(candidate.id, now) && now.key != 0) {
					AddOccluder(candidate.id, now);
				}
			}
			return EndLaunch();
		}
		std::span<const OccluderState> GetPicks() const { return {_picks.data(), _picks.size()}; }

		// null when none usable
		const OcclusionMap* PrepareMap();

		// scene pass should fill GetCandidates when true
		bool WantsCandidates() const { return _wantsCandidates; }
		Vector<OccluderCandidate>& GetCandidates() { return _candidates; }
		bool WantsResults() const { return _rest <= 1; }
		Results& GetResults() { return _results; }

		void Clear();
	private:
		// bits below = 1 per flight
		static constexpr u32 MAP_BIT = 1u << 31;

		struct Occluder {
			u64 id = 0;
			OccluderState state;
			u32 maps = 0;
			u32 stillFrames = 0;
			bool moved = false;
			bool wanted = false;
			bool picked = false;
		};

		void UpdateCredit();
		void Compare(Occluder& occluder, const OccluderState& now);
		bool BeginLaunch();
		bool PickKnown(u64 id);
		void AddOccluder(u64 id, const OccluderState& state);
		u32 EndLaunch();

		Flight _flights[FLIGHTS];
		OcclusionMap _map;
		Vector<Occluder> _occluders{GetMemoryResource(MemTag::Graphics)};
		Vector<OccluderCandidate> _candidates{GetMemoryResource(MemTag::Graphics)};
		Vector<OccluderState> _picks{GetMemoryResource(MemTag::Graphics)};

		u64 _frame = 0;
		OcclusionCamera _camera;
		OcclusionCamera _nextCamera;
		OcclusionCamera _newestCamera;
		u32 _newestMap = 0;
		bool _newestIncomplete = true;
		bool _anyNew = false;
		bool _active = false;
		bool _wantsCandidates = false;
		bool _launched = false;
		bool _prepared = false;
		Results _results;
		// saved draws minus spent ones
		i32 _credit = 0;
		u32 _rest = 0;
		u32 _wait = 0;
	};

	// for tests
	SHALLTEAR_CORE_API void SetOcclusionCulling(bool enabled);
	bool CullsOccluded();

} // namespace Shalltear::GraphicsInternal
