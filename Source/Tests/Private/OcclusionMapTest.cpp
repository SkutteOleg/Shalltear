#include "TestsPCH.h"

#include "Graphics/OcclusionCulling.h"
#include "Graphics/ShadowReuse.h"

#include "Shalltear/Core/Math/Quat.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <utility>
#include <vector>

using namespace Shalltear;
using GraphicsInternal::DrawRuns;
using GraphicsInternal::OccluderState;
using GraphicsInternal::OcclusionCamera;
using GraphicsInternal::OcclusionCell;
using GraphicsInternal::OcclusionHistory;
using GraphicsInternal::OcclusionMap;

namespace {

	constexpr f32 FAR_AWAY = std::numeric_limits<f32>::max();

	f32 HitBox(const Vec3& from, const Vec3& direction, const AABB& box) {
		const f32 o[3] = {from.x, from.y, from.z};
		const f32 d[3] = {direction.x, direction.y, direction.z};
		const f32 low[3] = {box.min.x, box.min.y, box.min.z};
		const f32 high[3] = {box.max.x, box.max.y, box.max.z};
		f32 enter = -FAR_AWAY;
		f32 leave = FAR_AWAY;
		for (u32 axis = 0; axis < 3; ++axis) {
			const f32 a = (low[axis] - o[axis]) / d[axis];
			const f32 b = (high[axis] - o[axis]) / d[axis];
			enter = std::max(enter, std::min(a, b));
			leave = std::min(leave, std::max(a, b));
		}
		return enter <= leave && enter > 0.0f ? enter : FAR_AWAY;
	}

	OcclusionCamera CameraAt(const Vec3& position, f32 yaw = 0.0f, f32 pitch = 0.0f, Vec2I extent = Vec2I(320, 180)) {
		OcclusionCamera camera;
		camera.position = position;
		camera.extent = extent;
		camera.view = Mat4::TRS(position, Quat::FromEuler(Vec3(pitch, yaw, 0.0f)), Vec3::One()).Inverse();
		camera.projection = Mat4::PerspectiveReverseZ(60.0f, static_cast<f32>(extent.x) / static_cast<f32>(extent.y), 0.1f, 500.0f);
		return camera;
	}

	Vec3 DrawnEye(const OcclusionCamera& camera) {
		const Mat4& view = camera.view;
		f32 shift[3];
		for (u32 row = 0; row < 3; ++row) {
			shift[row] = static_cast<f32>(static_cast<f64>(view(row, 0)) * camera.position.x + static_cast<f64>(view(row, 1)) * camera.position.y +
										  static_cast<f64>(view(row, 2)) * camera.position.z + view(row, 3));
		}
		return view.Inverse().TransformVector(Vec3(shift[0], shift[1], shift[2])) * -1.0f;
	}

	AABB FromCamera(const AABB& box, const OcclusionCamera& camera) { return AABB(box.min - camera.position, box.max - camera.position); }

	std::vector<OcclusionCell> Capture(const OcclusionCamera& camera, const std::vector<AABB>& boxes) {
		const Vec2I extent = camera.extent;
		const Mat4 world = camera.view.Inverse();
		const Mat4& p = camera.projection;
		const Vec3 eye = DrawnEye(camera);
		std::vector<AABB> near;
		for (const AABB& box : boxes) {
			near.push_back(FromCamera(box, camera));
		}
		std::vector<f32> depth(static_cast<size_t>(extent.x) * extent.y);
		for (i32 y = 0; y < extent.y; ++y) {
			for (i32 x = 0; x < extent.x; ++x) {
				const Vec2 clip(2.0f * (static_cast<f32>(x) + 0.5f) / static_cast<f32>(extent.x) - 1.0f,
								1.0f - 2.0f * (static_cast<f32>(y) + 0.5f) / static_cast<f32>(extent.y));
				const Vec3 ray = world.TransformVector(Vec3((clip.x - p(0, 2)) / p(0, 0), (clip.y - p(1, 2)) / p(1, 1), 1.0f));
				f32 hit = FAR_AWAY;
				for (const AABB& box : near) {
					hit = std::min(hit, HitBox(eye, ray, box));
				}
				depth[static_cast<size_t>(y) * extent.x + x] = hit < FAR_AWAY ? std::clamp(p(2, 2) + p(2, 3) / hit, 0.0f, 1.0f) : 0.0f;
			}
		}
		const i32 size = static_cast<i32>(GraphicsInternal::OcclusionCellPixels(extent));
		const Vec2I count = GraphicsInternal::OcclusionCellCount(extent);
		std::vector<OcclusionCell> cells;
		const auto at = [&](i32 x, i32 y) { return depth[static_cast<size_t>(y) * extent.x + x]; };
		for (i32 cell = 0; cell < count.x * count.y; ++cell) {
			const Vec2I first((cell % count.x) * size, (cell / count.x) * size);
			OcclusionCell& out = cells.emplace_back(OcclusionCell{1.0f, 0.0f, 0.0f});
			Vec2 lowest(1.0f, 1.0f);
			Vec2 highest(-1.0f, -1.0f);
			for (i32 y = first.y; y < std::min(first.y + size, extent.y); ++y) {
				for (i32 x = first.x; x < std::min(first.x + size, extent.x); ++x) {
					out.farthest = std::min(out.farthest, at(x, y));
					out.nearest = std::max(out.nearest, at(x, y));
					if (x + 1 < extent.x) {
						lowest.x = std::min(lowest.x, at(x + 1, y) - at(x, y));
						highest.x = std::max(highest.x, at(x + 1, y) - at(x, y));
					}
					if (y + 1 < extent.y) {
						lowest.y = std::min(lowest.y, at(x, y + 1) - at(x, y));
						highest.y = std::max(highest.y, at(x, y + 1) - at(x, y));
					}
				}
			}
			out.step = std::max({highest.x - lowest.x, highest.y - lowest.y, 0.0f});
		}
		return cells;
	}

	AABB Box(const Vec3& center, const Vec3& half) {
		return AABB(center - half, center + half);
	}

	const AABB LeftWall = Box(Vec3(-3.0f, 0.0f, 10.0f), Vec3(2.0f, 3.0f, 0.2f));
	const AABB RightWall = Box(Vec3(3.0f, 0.0f, 10.0f), Vec3(2.0f, 3.0f, 0.2f));
	const AABB LeftCrate = Box(Vec3(-4.5f, 0.0f, 15.0f), Vec3(0.3f, 0.3f, 0.3f));
	const AABB RightCrate = Box(Vec3(4.5f, 0.0f, 15.0f), Vec3(0.3f, 0.3f, 0.3f));

	class OcclusionHistoryTest : public ::testing::Test {
	protected:
		struct Thing {
			AABB bounds;
			u64 key = 1;
		};

		OcclusionHistory _history;
		std::vector<Thing> _things{{LeftWall}, {RightWall}};
		OcclusionHistory::Results _results{400, 400, 1000, 400, 1000, 400, 0, 0};
		std::vector<OcclusionCell> _cells[OcclusionHistory::FLIGHTS];
		const OcclusionMap* _map = nullptr;
		u64 _frame = 100;
		u32 _launched = OcclusionHistory::FLIGHTS;
		u32 _launches = 0;
		u32 _drawn = 0;
		bool _loses = false;

		bool Draw(const OcclusionCamera& camera) {
			if (!_history.Begin(++_frame, camera)) {
				return false;
			}
			for (u32 flight = _history.FindLanded(); flight < OcclusionHistory::FLIGHTS; flight = _history.FindLanded()) {
				_history.Land(flight, _loses ? std::span<const OcclusionCell>{} : _cells[flight]);
			}
			const auto find = [&](u64 id, OccluderState& out) {
				const Thing& thing = _things[id - 1];
				out.key = thing.key;
				out.bounds = thing.bounds;
				return thing.key != 0;
			};
			_history.Check(find);
			_launched = _history.Launch(find);
			_drawn = 0;
			if (_launched < OcclusionHistory::FLIGHTS) {
				++_launches;
				std::vector<AABB> boxes;
				for (const OccluderState& pick : _history.GetPicks()) {
					boxes.push_back(pick.bounds);
				}
				_drawn = static_cast<u32>(boxes.size());
				_cells[_launched] = Capture(_history.GetFlight(_launched).camera, boxes);
			}
			_map = _history.PrepareMap();
			for (u64 id = 1; id <= _things.size() && _history.WantsCandidates(); ++id) {
				_history.GetCandidates().push_back({1.0f, id});
			}
			_history.GetResults() = _results;
			return true;
		}

		void Settle(const OcclusionCamera& camera = CameraAt(Vec3::Zero())) {
			for (u32 frame = 0; frame < 10; ++frame) {
				ASSERT_TRUE(Draw(camera));
			}
			ASSERT_NE(_map, nullptr);
			ASSERT_TRUE(Hides(LeftCrate));
			ASSERT_TRUE(Hides(RightCrate));
		}

		bool Hides(const AABB& bounds) const { return _map && _map->Hides(bounds); }
	};

} // anonymous namespace

TEST(OcclusionMapTest, HiddenBoxesHaveNoClearRay) {
	std::mt19937 random(7);
	const auto uniform = [&](f32 low, f32 high) { return std::uniform_real_distribution<f32>(low, high)(random); };
	const auto anywhere = [&](const Vec3& low, const Vec3& high) { return Vec3(uniform(low.x, high.x), uniform(low.y, high.y), uniform(low.z, high.z)); };
	const std::pair<f32, f32> moves[] = {{0.0f, 0.0f}, {0.0f, 1048576.0f}, {0.02f, 0.0f}, {0.2f, 0.0f}};
	for (const auto& [travel, away] : moves) {
		SCOPED_TRACE(travel + away);
		const Vec3 origin(away, 0.0f, away);
		u32 hidden = 0;
		u32 behind = 0;
		u32 rays = 0;
		u32 clearRays = 0;
		for (u32 scene = 0; scene < 5; ++scene) {
			std::vector<AABB> walls;
			for (u32 i = 0; i < 24; ++i) {
				const bool along = i % 2 == 0;
				const Vec3 half(along ? uniform(1.0f, 6.0f) : 0.2f, uniform(1.0f, 5.0f), along ? 0.2f : uniform(1.0f, 6.0f));
				walls.push_back(Box(origin + anywhere(Vec3(-20.0f, -2.0f, 5.0f), Vec3(20.0f, 4.0f, 40.0f)), half));
			}
			const OcclusionCamera from = CameraAt(origin + anywhere(Vec3(-2.0f, 0.0f, 0.0f), Vec3(2.0f, 2.0f, 0.0f)), uniform(-20.0f, 20.0f), uniform(-10.0f, 10.0f));
			OcclusionMap map;
			map.Set(from, Capture(from, walls));
			ASSERT_TRUE(map.IsSet());
			for (u32 look = 0; look < 3; ++look) {
				const Vec3 step = anywhere(Vec3(-1.0f, -0.3f, -1.0f), Vec3(1.0f, 0.3f, 1.0f)).Normalized() * travel;
				OcclusionCamera to = from;
				to.position += step;
				const Quat turn = Quat::FromEuler(Vec3(0.0f, travel > 0.0f ? uniform(-5.0f, 5.0f) : 0.0f, 0.0f));
				to.view = travel > 0.0f ? (Mat4::Translation(step) * from.view.Inverse() * Mat4::FromQuat(turn)).Inverse() : from.view;
				map.LookFrom(to);
				const Vec3 eye = DrawnEye(to);
				for (u32 i = 0; i < 150; ++i) {
					const AABB target = Box(origin + anywhere(Vec3(-25.0f, -3.0f, 8.0f), Vec3(25.0f, 5.0f, 55.0f)), anywhere(Vec3(0.05f, 0.05f, 0.05f), Vec3::One()));
					const bool hides = map.Hides(target);
					u32 inView = 0;
					u32 clear = 0;
					for (u32 sample = 0; sample < 24; ++sample) {
						const AABB near = FromCamera(target, to);
						const Vec3 ray = anywhere(near.min, near.max) - eye;
						const Vec3 seen = to.view.TransformVector(ray);
						if (seen.z > 0.1f && std::abs(seen.x * to.projection(0, 0)) <= seen.z && std::abs(seen.y * to.projection(1, 1)) <= seen.z) {
							++inView;
							clear += std::any_of(walls.begin(), walls.end(), [&](const AABB& wall) { return HitBox(eye, ray, FromCamera(wall, to)) < 1.0f; }) ? 0u : 1u;
						}
					}
					behind += inView > 0 && clear == 0 ? 1u : 0u;
					hidden += hides && inView > 0 ? 1u : 0u;
					rays += hides ? inView : 0u;
					clearRays += hides ? clear : 0u;
				}
			}
		}
		EXPECT_GT(hidden, behind / 3) << behind << " boxes were behind walls";
		EXPECT_LE(clearRays, rays / 5000) << rays << " rays";
	}
}

TEST(OcclusionMapTest, FarViewMatchesNearOne) {
	std::mt19937 random(11);
	const auto uniform = [&](f32 low, f32 high) { return std::uniform_real_distribution<f32>(low, high)(random); };
	const auto anywhere = [&](const Vec3& low, const Vec3& high) { return Vec3(uniform(low.x, high.x), uniform(low.y, high.y), uniform(low.z, high.z)); };
	const Vec3 origin(1048576.0f, 0.0f, 1048576.0f);
	u32 hidden = 0;
	u32 mismatches = 0;
	for (u32 look = 0; look < 6; ++look) {
		const f32 yaw = uniform(-30.0f, 30.0f);
		const f32 pitch = uniform(-10.0f, 10.0f);
		const OcclusionCamera away = CameraAt(origin + anywhere(Vec3(-2.0f, 0.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f)), yaw, pitch);
		const OcclusionCamera close = CameraAt(DrawnEye(away), yaw, pitch);
		std::vector<AABB> walls;
		for (u32 i = 0; i < 12; ++i) {
			walls.push_back(Box(origin + anywhere(Vec3(-12.0f, -2.0f, 8.0f), Vec3(12.0f, 4.0f, 20.0f)), Vec3(uniform(1.0f, 5.0f), uniform(1.0f, 5.0f), 0.25f)));
		}
		const std::vector<OcclusionCell> cells = Capture(away, walls);
		OcclusionMap awayMap;
		awayMap.Set(away, cells);
		awayMap.LookFrom(away);
		OcclusionMap closeMap;
		closeMap.Set(close, cells);
		closeMap.LookFrom(close);
		for (u32 i = 0; i < 2000; ++i) {
			const AABB target = Box(origin + anywhere(Vec3(-15.0f, -3.0f, 10.0f), Vec3(15.0f, 5.0f, 40.0f)), anywhere(Vec3(0.125f, 0.125f, 0.125f), Vec3::One()));
			const bool hides = awayMap.Hides(target);
			hidden += hides ? 1u : 0u;
			mismatches += hides != closeMap.Hides(FromCamera(target, away)) ? 1u : 0u;
		}
	}
	EXPECT_GT(hidden, 1000u);
	EXPECT_LE(mismatches, 2u);
}

TEST(OcclusionMapTest, RemovedSurfaceHidesNothing) {
	const OcclusionCamera camera = CameraAt(Vec3::Zero());
	OcclusionMap map;
	map.Set(camera, Capture(camera, {LeftWall, RightWall}));
	const AABB leftStack = Box(Vec3(-4.0f, 0.0f, 15.0f), Vec3(1.5f, 2.0f, 0.3f));
	const AABB rightStack = Box(Vec3(4.0f, 0.0f, 15.0f), Vec3(1.5f, 2.0f, 0.3f));
	map.LookFrom(camera);
	for (const AABB& box : {LeftCrate, RightCrate, leftStack, rightStack}) {
		ASSERT_TRUE(map.Hides(box));
	}
	map.Remove(LeftWall);
	map.LookFrom(camera);
	EXPECT_FALSE(map.Hides(LeftCrate));
	EXPECT_FALSE(map.Hides(leftStack));
	EXPECT_TRUE(map.Hides(RightCrate));
	EXPECT_TRUE(map.Hides(rightStack));
}

TEST(OcclusionMapTest, MoveWidensMargin) {
	const OcclusionCamera camera = CameraAt(Vec3::Zero());
	OcclusionMap map;
	map.Set(camera, Capture(camera, {LeftWall, RightWall}));
	const AABB nearEdge = Box(Vec3(-1.69f, 0.0f, 15.1f), Vec3(0.1f, 0.1f, 0.1f));
	map.LookFrom(camera);
	EXPECT_TRUE(map.Hides(nearEdge));
	map.LookFrom(CameraAt(Vec3(0.0001f, 0.0f, 0.0f)));
	EXPECT_FALSE(map.Hides(nearEdge));
	EXPECT_TRUE(map.Hides(LeftCrate));
}

TEST(OcclusionMapTest, StepAsideShowsBoxPastWall) {
	const OcclusionCamera camera = CameraAt(Vec3::Zero());
	OcclusionMap map;
	map.Set(camera, Capture(camera, {RightWall}));
	const AABB crate = Box(Vec3(3.0f, 0.0f, 15.3f), Vec3(0.5f, 0.5f, 0.3f));
	for (const auto& [aside, hides] : {std::pair(0.0f, true), std::pair(0.3f, true), std::pair(-0.1f, true), std::pair(-2.6f, false)}) {
		map.LookFrom(CameraAt(Vec3(aside, 0.0f, 0.0f)));
		EXPECT_EQ(map.Hides(crate), hides) << "aside " << aside;
	}
}

TEST(OcclusionMapTest, TurnShowsBoxPastMapEdge) {
	const OcclusionCamera camera = CameraAt(Vec3::Zero());
	OcclusionMap map;
	map.Set(camera, Capture(camera, {Box(Vec3(4.5f, 0.0f, 8.0f), Vec3(4.5f, 5.0f, 0.2f))}));
	const AABB crossing = Box(Vec3(13.0f, 0.0f, 14.0f), Vec3(7.0f, 1.0f, 0.5f));
	map.LookFrom(camera);
	EXPECT_TRUE(map.Hides(crossing));
	map.LookFrom(CameraAt(Vec3(0.0f, 0.0f, 0.2f)));
	EXPECT_TRUE(map.Hides(crossing));
	map.LookFrom(CameraAt(Vec3::Zero(), 20.0f));
	EXPECT_FALSE(map.Hides(crossing));
}

TEST(OcclusionMapTest, RefusesOtherProjections) {
	OcclusionCamera camera = CameraAt(Vec3::Zero());
	EXPECT_TRUE(OcclusionMap::Supports(camera));
	OcclusionCamera flat = camera;
	flat.projection = Mat4::OrthographicReverseZ(-8.0f, 8.0f, -4.5f, 4.5f, 0.1f, 500.0f);
	EXPECT_FALSE(OcclusionMap::Supports(flat));
	for (u32 row = 0; row < 4; ++row) {
		for (u32 column = 0; column < 4; ++column) {
			OcclusionCamera other = camera;
			other.projection(row, column) = -0.5f;
			const bool allowed = (column == 2 && row < 3) || (row == column && row < 2);
			EXPECT_EQ(OcclusionMap::Supports(other), allowed) << "row " << row << " column " << column;
		}
	}
}

TEST(OcclusionMapTest, PredictionRepeatsMotion) {
	const auto at = [](u32 frame) {
		Mat4 world = Mat4::Translation(Vec3(20.0f, 2.0f, -7.0f));
		for (u32 i = 0; i < frame; ++i) {
			world = world * Mat4::TRS(Vec3(0.02f, 0.0f, 0.1f), Quat::FromEuler(Vec3(0.0f, 2.0f, 0.0f)), Vec3::One());
		}
		OcclusionCamera camera = CameraAt(Vec3::Zero());
		camera.view = world.Inverse();
		camera.position = Vec3(world(0, 3), world(1, 3), world(2, 3));
		return camera;
	};
	const OcclusionCamera next = GraphicsInternal::PredictCamera(at(4), at(5), 2);
	const OcclusionCamera wanted = at(7);
	EXPECT_LT(Vec3::Distance(next.position, wanted.position), 1e-3f);
	for (u32 row = 0; row < 3; ++row) {
		for (u32 column = 0; column < 4; ++column) {
			EXPECT_NEAR(next.view(row, column), wanted.view(row, column), 1e-3f);
		}
	}
}

TEST_F(OcclusionHistoryTest, StillViewNeedsOneMap) {
	Settle();
	_launches = 0;
	for (u32 frame = 0; frame < 100; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		ASSERT_TRUE(Hides(LeftCrate));
	}
	EXPECT_EQ(_launches, 0u);
}

TEST_F(OcclusionHistoryTest, MovingViewDrawsMapsAhead) {
	Settle();
	Vec3 position = Vec3::Zero();
	const Vec3 step(0.03f, 0.0f, 0.02f);
	ASSERT_TRUE(Draw(CameraAt(position)));
	for (u32 frame = 0; frame < 20; ++frame) {
		position += step;
		ASSERT_TRUE(Draw(CameraAt(position)));
		EXPECT_TRUE(Hides(LeftCrate)) << "frame " << frame;
		if (frame == 0) {
			continue;
		}
		ASSERT_LT(_launched, OcclusionHistory::FLIGHTS);
		EXPECT_LT(Vec3::Distance(_history.GetFlight(_launched).camera.position, position + step * 2.0f), 1e-3f) << "frame " << frame;
	}
}

TEST_F(OcclusionHistoryTest, MovedOccluderLeavesEachMap) {
	Settle();
	Vec3 position = Vec3::Zero();
	for (u32 frame = 0; frame < 6; ++frame) {
		position += Vec3(0.01f, 0.0f, 0.0f);
		ASSERT_TRUE(Draw(CameraAt(position)));
	}
	ASSERT_TRUE(Hides(LeftCrate));
	_things[0].bounds = Box(Vec3(-3.0f, 20.0f, 10.0f), Vec3(2.0f, 3.0f, 0.2f));
	_things[0].key = 2;
	for (u32 frame = 0; frame < 12; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(position)));
		EXPECT_FALSE(Hides(LeftCrate)) << "frame " << frame;
		EXPECT_TRUE(Hides(RightCrate)) << "frame " << frame;
	}
}

TEST_F(OcclusionHistoryTest, GoneOccluderLeavesEachMap) {
	Settle();
	_things[1].key = 0;
	for (u32 frame = 0; frame < 12; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		EXPECT_TRUE(Hides(LeftCrate)) << "frame " << frame;
		EXPECT_FALSE(Hides(RightCrate)) << "frame " << frame;
	}
}

TEST_F(OcclusionHistoryTest, RestlessOccluderWaitsToJoin) {
	Settle();
	for (u32 frame = 0; frame < 40; ++frame) {
		_things[0].bounds = Box(Vec3(-3.0f, 0.001f * static_cast<f32>(frame), 10.0f), Vec3(2.0f, 3.0f, 0.2f));
		++_things[0].key;
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		EXPECT_FALSE(Hides(LeftCrate)) << "frame " << frame;
	}
	_launches = 0;
	u32 frames = 0;
	while (!Hides(LeftCrate) && frames < 200) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		EXPECT_TRUE(Hides(RightCrate)) << "frame " << frames;
		++frames;
	}
	EXPECT_GT(frames, 30u);
	EXPECT_LT(frames, 80u);
	EXPECT_LE(_launches, 3u);
}

TEST_F(OcclusionHistoryTest, NewOccluderJoinsAtRest) {
	_things.pop_back();
	for (u32 frame = 0; frame < 20; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
	}
	ASSERT_TRUE(Hides(LeftCrate));
	ASSERT_FALSE(Hides(RightCrate));
	_things.push_back({RightWall});
	u32 frames = 0;
	while (!Hides(RightCrate) && frames < 200) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		++frames;
	}
	EXPECT_LT(frames, 50u);
}

TEST_F(OcclusionHistoryTest, LittleHiddenRestsLonger) {
	_results = {400, 0, 1000, 0, 1000, 0, 0, 0};
	Vec3 position = Vec3::Zero();
	const auto walk = [&](u32 frames) {
		_launches = 0;
		for (u32 frame = 0; frame < frames; ++frame) {
			position += Vec3(0.01f, 0.0f, 0.0f);
			ASSERT_TRUE(Draw(CameraAt(position)));
		}
	};
	walk(200);
	walk(200);
	EXPECT_LE(_launches, 25u);
	_results = {400, 400, 1000, 600, 1000, 600, 0, 0};
	walk(60);
	walk(50);
	EXPECT_EQ(_launches, 50u);
	_results = {400, 0, 1000, 0, 1000, 0, 0, 0};
	walk(40);
	EXPECT_GT(_launches, 10u);
}

TEST_F(OcclusionHistoryTest, MergedDrawsWeighLess) {
	const auto launches = [&] {
		_launches = 0;
		for (u32 frame = 0; frame < 100; ++frame) {
			EXPECT_TRUE(Draw(CameraAt(Vec3(0.01f * static_cast<f32>(_frame % 50), 0.0f, 0.0f))));
		}
		return _launches;
	};
	_results = {400, 400, 4000, 800, 4000, 800, 0, 0};
	EXPECT_GT(launches(), 80u);
	_results.runs = 1000;
	_results.hiddenRuns = 120;
	launches();
	EXPECT_LT(launches(), 20u);
	_results.triangles = _results.hiddenTriangles = 4000000;
	launches();
	EXPECT_GT(launches(), 80u);
	_results.triangles = _results.hiddenTriangles = 0;
	_results.passes = 2;
	launches();
	EXPECT_GT(launches(), 80u);
}

TEST(DrawRunsTest, CountsEachKeyOnce) {
	const auto fill = [](DrawRuns& runs, u64 first, u64 end) {
		for (u64 value = first; value < end; ++value) {
			GraphicsInternal::KeyMixer key;
			key.Add(value / 10);
			key.Add(value % 10);
			runs.Add(key.Get());
		}
	};
	DrawRuns runs;
	EXPECT_EQ(runs.Count(), 0u);
	fill(runs, 0, 100);
	fill(runs, 0, 100);
	EXPECT_NEAR(static_cast<f64>(runs.Count()), 100.0, 5.0);
	DrawRuns others;
	fill(others, 50, 1500);
	runs.Merge(others);
	EXPECT_NEAR(static_cast<f64>(runs.Count()), 1500.0, 100.0);
}

TEST_F(OcclusionHistoryTest, FewDrawsNeedNoMap) {
	_results = {0, 0, 100, 0, 100, 0, 0, 0};
	for (u32 frame = 0; frame < 20; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3(0.01f * static_cast<f32>(frame), 0.0f, 0.0f))));
		EXPECT_FALSE(_history.WantsCandidates());
	}
	EXPECT_EQ(_launches, 0u);
}

TEST_F(OcclusionHistoryTest, LostMapsRestToo) {
	_loses = true;
	for (u32 frame = 0; frame < 200; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
		EXPECT_EQ(_map, nullptr);
	}
	EXPECT_LE(_launches, 40u);
	_loses = false;
	for (u32 frame = 0; frame < 80; ++frame) {
		ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
	}
	EXPECT_TRUE(Hides(LeftCrate));
}

TEST_F(OcclusionHistoryTest, OtherProjectionForgetsMaps) {
	Settle();
	OcclusionCamera flat = CameraAt(Vec3::Zero());
	flat.projection = Mat4::OrthographicReverseZ(-8.0f, 8.0f, -4.5f, 4.5f, 0.1f, 500.0f);
	EXPECT_FALSE(Draw(flat));
	ASSERT_TRUE(Draw(CameraAt(Vec3::Zero())));
	EXPECT_EQ(_map, nullptr);
}
