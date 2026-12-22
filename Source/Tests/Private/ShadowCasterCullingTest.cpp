#include "TestsPCH.h"

#include "Graphics/ShadowCascades.h"
#include "Graphics/ShadowCasterCulling.h"

#include "CookHarness.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>

using namespace Shalltear;
using Shalltear::GraphicsInternal::BuildCascadeViews;
using Shalltear::GraphicsInternal::BuildCasterVolume;
using Shalltear::GraphicsInternal::CascadeGrid;
using Shalltear::GraphicsInternal::CascadeReceiverDepths;
using Shalltear::GraphicsInternal::CascadeSplits;
using Shalltear::GraphicsInternal::CascadeView;
using Shalltear::GraphicsInternal::CullVolume;
using Shalltear::GraphicsInternal::ShadowFilterReachTexels;
using Shalltear::GraphicsInternal::ShadowReceiverMargin;
using Shalltear::GraphicsInternal::ShadowReceiverRect;
using Shalltear::GraphicsInternal::ShadowReceiverRoom;
using Shalltear::GraphicsInternal::SolveCascadeSplits;

namespace {

	Mat4 CameraView() {
		return Mat4::LookAt(Vec3::Zero(), Vec3(0.0f, 0.0f, 1.0f));
	}

	Mat4 CameraProjection() {
		return Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	}

	Mat4 OpenMap() {
		return Mat4::OrthographicReverseZ(-2000.0f, 2000.0f, -2000.0f, 2000.0f, -2000.0f, 2000.0f);
	}

	bool Holds(const CullVolume& volume, const Vec3& point) {
		return volume.Intersects(AABB(point, point));
	}

	CullVolume SunFromAbove(f32 margin) {
		return BuildCasterVolume(OpenMap(), CameraView(), CameraProjection(), Vec2(1.0f, 10.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), margin);
	}

} // namespace

TEST(ShadowCasterCullingTest, SunExtrudesTowardLight) {
	const CullVolume volume = SunFromAbove(0.1f);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 0.0f, 5.0f)));
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 50.0f, 5.0f)));
	EXPECT_TRUE(Holds(volume, Vec3(2.0f, 300.0f, 8.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, -50.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(20.0f, 0.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 30.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 50.0f, 30.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 0.5f)));
}

TEST(ShadowCasterCullingTest, MarginWidensVolume) {
	const f32 margin = 0.5f;
	const CullVolume volume = SunFromAbove(margin);
	const f32 cos30 = std::cos(30.0f * Math::DEG_TO_RAD);
	auto rightOf = [&](f32 outside) {
		return Vec3((2.5f + outside) / cos30, 0.0f, 5.0f);
	};
	auto below = [&](f32 outside) {
		return Vec3(0.0f, -(2.5f + outside) / cos30, 5.0f);
	};
	EXPECT_TRUE(Holds(volume, rightOf(0.5f * margin)));
	EXPECT_FALSE(Holds(volume, rightOf(2.0f * margin)));
	EXPECT_TRUE(Holds(volume, below(0.5f * margin)));
	EXPECT_FALSE(Holds(volume, below(2.0f * margin)));
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 0.0f, 10.0f + 0.5f * margin)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 10.0f + 2.0f * margin)));
}

TEST(ShadowCasterCullingTest, LampHullSpansLightAndReceivers) {
	const Vec3 lamp(0.0f, 8.0f, 5.0f);
	const CullVolume volume =
		BuildCasterVolume(OpenMap(), CameraView(), CameraProjection(), Vec2(1.0f, 10.0f), Vec4(lamp, 1.0f), 0.1f);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 4.0f, 5.0f)));
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 7.5f, 5.0f)));
	EXPECT_TRUE(Holds(volume, (lamp + Vec3(5.7f, 5.7f, 10.0f)) * 0.5f));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 20.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, -20.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(10.0f, 8.0f, 5.0f)));
}

TEST(ShadowCasterCullingTest, LampAmongReceiversKeepsThem) {
	const CullVolume volume = BuildCasterVolume(OpenMap(), CameraView(), CameraProjection(), Vec2(1.0f, 10.0f),
												Vec4(0.0f, 0.0f, 5.0f, 1.0f), 0.1f);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 0.0f, 5.0f)));
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 2.0f, 8.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 10.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 20.0f)));
}

TEST(ShadowCasterCullingTest, MapPlanesStillApply) {
	const Mat4 map = Mat4::OrthographicReverseZ(-3.0f, 3.0f, -3.0f, 3.0f, -200.0f, 3.0f);
	const CullVolume volume =
		BuildCasterVolume(map, CameraView(), CameraProjection(), Vec2(1.0f, 10.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), 0.1f);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 0.0f, 2.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 5.0f)));
}

TEST(ShadowCasterCullingTest, VolumeWithoutMapMatchesOpenMap) {
	const CullVolume open = BuildCasterVolume(CameraView(), CameraProjection(), Vec2(1.0f, 10.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), 0.1f);
	const CullVolume clipped = SunFromAbove(0.1f);
	const Vec3 points[] = {Vec3(0.0f, 0.0f, 5.0f), Vec3(0.0f, 50.0f, 5.0f), Vec3(2.0f, 300.0f, 8.0f), Vec3(0.0f, -50.0f, 5.0f),
						   Vec3(20.0f, 0.0f, 5.0f), Vec3(0.0f, 0.0f, 30.0f), Vec3(0.0f, 50.0f, 30.0f), Vec3(0.0f, 0.0f, 0.5f)};
	for (const Vec3& point : points) {
		EXPECT_EQ(Holds(open, point), Holds(clipped, point)) << point.x << ' ' << point.y << ' ' << point.z;
	}
	EXPECT_TRUE(Holds(open, Vec3(0.0f, 5000.0f, 5.0f)));
	EXPECT_FALSE(Holds(clipped, Vec3(0.0f, 5000.0f, 5.0f)));
}

TEST(ShadowCasterCullingTest, DegenerateVolumeWithoutMapKeepsAll) {
	const CullVolume volume = BuildCasterVolume(CameraView(), CameraProjection(), Vec2(1.0f, 10.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f),
												std::numeric_limits<f32>::infinity());
	EXPECT_EQ(volume.planeCount, 0u);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, -500.0f, -500.0f)));
	const CullVolume none = BuildCasterVolume(CameraView(), CameraProjection(), Vec2(200.0f, 300.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), 0.1f);
	EXPECT_FALSE(none.Intersects(AABB(Vec3(-500.0f), Vec3(500.0f))));
}

TEST(ShadowCasterCullingTest, NoReceiversRejectsAll) {
	const CullVolume volume = BuildCasterVolume(OpenMap(), CameraView(), CameraProjection(), Vec2(200.0f, 300.0f),
												Vec4(0.0f, 1.0f, 0.0f, 0.0f), 0.1f);
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 5.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, 250.0f)));
	EXPECT_FALSE(volume.Intersects(AABB(Vec3(-500.0f), Vec3(500.0f))));
}

TEST(ShadowCasterCullingTest, OrthographicKeepsReceiversBehindEye) {
	const Mat4 projection = Mat4::OrthographicReverseZ(-10.0f, 10.0f, -10.0f, 10.0f, -500.0f, 500.0f);
	const CullVolume volume =
		BuildCasterVolume(OpenMap(), CameraView(), projection, Vec2(-std::numeric_limits<f32>::infinity(), 20.0f),
						  Vec4(0.0f, 1.0f, 0.0f, 0.0f), 0.1f);
	EXPECT_TRUE(Holds(volume, Vec3(0.0f, 0.0f, -100.0f)));
	EXPECT_TRUE(Holds(volume, Vec3(9.0f, 40.0f, -480.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, 0.0f, -600.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(30.0f, 0.0f, 0.0f)));
	EXPECT_FALSE(Holds(volume, Vec3(0.0f, -30.0f, 0.0f)));
}

TEST(ShadowCasterCullingTest, RelevantCastersAlwaysKept) {
	std::mt19937 random(0x5eedu);
	auto uniform = [&](f32 low, f32 high) {
		return std::uniform_real_distribution<f32>(low, high)(random);
	};
	auto onSphere = [&]() {
		Vec3 v;
		do {
			v = Vec3(uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f));
		} while (v.LengthSquared() < 1e-3f || v.LengthSquared() > 1.0f);
		return v.Normalized();
	};

	u32 checked = 0;
	for (u32 config = 0; config < 300; ++config) {
		const Vec3 eye(uniform(-50.0f, 50.0f), uniform(-50.0f, 50.0f), uniform(-50.0f, 50.0f));
		const Mat4 view = Mat4::LookAt(eye, eye + onSphere());
		const bool orthographic = config % 4 == 3;
		const f32 nearPlane = orthographic ? uniform(-200.0f, 0.0f) : uniform(0.05f, 1.0f);
		const f32 farPlane = uniform(50.0f, 400.0f);
		const f32 tanHalfY = std::tan(uniform(10.0f, 60.0f) * Math::DEG_TO_RAD);
		const f32 aspect = uniform(0.5f, 2.5f);
		const f32 halfHeight = uniform(2.0f, 40.0f);
		const Mat4 projection = orthographic
									? Mat4::OrthographicReverseZ(-halfHeight * aspect, halfHeight * aspect, -halfHeight, halfHeight, nearPlane, farPlane)
									: Mat4::PerspectiveReverseZ(2.0f * std::atan(tanHalfY) / Math::DEG_TO_RAD, aspect, nearPlane, farPlane);
		const f32 sliceNear = uniform(nearPlane, farPlane * 0.5f);
		const f32 sliceFar = uniform(sliceNear + 0.5f, farPlane);
		const Vec2 depths(config % 5 == 0 ? -std::numeric_limits<f32>::infinity() : sliceNear, sliceFar);
		const bool directional = config % 2 == 0;
		const Vec3 lamp = eye + onSphere() * uniform(0.0f, 120.0f);
		const Vec4 light = directional ? Vec4(onSphere(), 0.0f) : Vec4(lamp, 1.0f);
		const f32 margin = uniform(0.01f, 1.0f);
		const CullVolume volume = BuildCasterVolume(OpenMap(), view, projection, depths, light, margin);

		const Mat4 inverseView = view.Inverse();
		const f32 lowest = Math::Max(depths.x, nearPlane);
		for (u32 sample = 0; sample < 40; ++sample) {
			const f32 depth = uniform(lowest, sliceFar);
			const f32 spread = orthographic ? 1.0f : depth;
			const f32 halfY = orthographic ? halfHeight : tanHalfY;
			const Vec4 local(uniform(-1.0f, 1.0f) * halfY * aspect * spread, uniform(-1.0f, 1.0f) * halfY * spread, depth, 1.0f);
			const Vec3 receiver = (inverseView * local).XYZ();
			const Vec3 jitter = onSphere() * (margin * uniform(0.0f, 0.9f));
			const Vec3 caster = directional ? receiver + light.XYZ() * uniform(0.0f, 300.0f)
											: receiver + (lamp - receiver) * uniform(0.0f, 1.0f);
			ASSERT_TRUE(Holds(volume, caster + jitter)) << "config " << config << " sample " << sample;
			++checked;
		}
	}
	EXPECT_EQ(checked, 300u * 40u);
}

TEST(ShadowCasterCullingTest, NormalOffsetLookupsKeepCasters) {
	std::mt19937 random(0x0ff5e7u);
	auto uniform = [&](f32 low, f32 high) {
		return std::uniform_real_distribution<f32>(low, high)(random);
	};
	auto onSphere = [&]() {
		Vec3 v;
		do {
			v = Vec3(uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f));
		} while (v.LengthSquared() < 1e-3f || v.LengthSquared() > 1.0f);
		return v.Normalized();
	};

	const Mat4 view = CameraView();
	const Mat4 projection = CameraProjection();
	const Mat4 inverseView = view.Inverse();
	const Vec2 depths(1.0f, 10.0f);
	const f32 tanHalf = std::tan(30.0f * Math::DEG_TO_RAD);
	u32 checked = 0;
	u32 widened = 0;
	for (u32 config = 0; config < 200; ++config) {
		const bool directional = config % 2 == 0;
		const Vec3 lamp = Vec3(0.0f, 0.0f, 5.5f) + onSphere() * uniform(0.0f, 20.0f);
		const Vec4 light = directional ? Vec4(onSphere(), 0.0f) : Vec4(lamp, 1.0f);
		const u32 taps = 1 + 2 * (config % 4);
		const f32 texel = uniform(0.0005f, 0.005f);
		const f32 normalBias = uniform(0.0f, 4.0f);
		const f32 normalOffset = uniform(0.02f, 0.5f);
		const CullVolume volume = BuildCasterVolume(OpenMap(), view, projection, depths, light,
													ShadowReceiverMargin(taps, texel, normalBias, normalOffset));
		const CullVolume texelOnly = BuildCasterVolume(OpenMap(), view, projection, depths, light,
													   ShadowReceiverMargin(taps, texel, normalBias, 0.0f));
		const f32 tapReach = texel * ShadowFilterReachTexels(taps) * std::sqrt(2.0f) * 0.9f;
		for (u32 sample = 0; sample < 40; ++sample) {
			const f32 depth = uniform(depths.x, depths.y);
			Vec2 across(uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f));
			if (sample % 2 == 0) {
				(sample % 4 == 0 ? across.x : across.y) = uniform(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
			}
			const Vec3 receiver = (inverseView * Vec4(across.x * tanHalf * depth, across.y * tanHalf * depth, depth, 1.0f)).XYZ();
			const Vec3 toLight = directional ? light.XYZ() : (lamp - receiver).Normalized();
			const Vec3 normal = onSphere();
			const f32 facing = Math::Clamp(Vec3::Dot(normal, toLight), 0.0f, 1.0f);
			const f32 sinTheta = std::sqrt(1.0f - facing * facing);
			const Vec3 lookup = receiver + normal * ((texel * normalBias + normalOffset) * sinTheta);
			const f32 along = sample % 3 == 0 ? 0.0f : uniform(0.0f, 1.0f);
			const Vec3 caster = (directional ? lookup + toLight * (300.0f * along) : lookup + (lamp - lookup) * along) +
								onSphere() * (tapReach * uniform(0.0f, 1.0f));
			ASSERT_TRUE(Holds(volume, caster)) << "config " << config << " sample " << sample;
			widened += Holds(texelOnly, caster) ? 0u : 1u;
			++checked;
		}
	}
	EXPECT_EQ(checked, 200u * 40u);
	EXPECT_GT(widened, 300u);
}

TEST(ShadowCasterCullingTest, ReceiverRectFitsVisiblePoints) {
	std::mt19937 random(0x2ec7u);
	auto uniform = [&](f32 low, f32 high) {
		return std::uniform_real_distribution<f32>(low, high)(random);
	};
	auto onSphere = [&]() {
		Vec3 v;
		do {
			v = Vec3(uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f));
		} while (v.LengthSquared() < 1e-3f || v.LengthSquared() > 1.0f);
		return v.Normalized();
	};

	constexpr u32 SIDE = 1024;
	const f32 side = static_cast<f32>(SIDE);
	f32 covered = 0.0f;
	u32 rects = 0;
	for (u32 config = 0; config < 100; ++config) {
		const Vec3 eye(uniform(-200.0f, 200.0f), uniform(-20.0f, 20.0f), uniform(-200.0f, 200.0f));
		const Mat4 view = Mat4::LookAt(eye, eye + onSphere());
		const f32 tanHalfY = std::tan(uniform(15.0f, 40.0f) * Math::DEG_TO_RAD);
		const f32 aspect = uniform(0.5f, 2.4f);
		const Mat4 projection = Mat4::PerspectiveReverseZ(2.0f * std::atan(tanHalfY) / Math::DEG_TO_RAD, aspect, 0.1f, 500.0f);
		const CascadeSplits splits = SolveCascadeSplits(0.1f, uniform(40.0f, 200.0f), 4, uniform(4.0f, 17.0f));
		CascadeGrid grid;
		CascadeView cascades[4];
		ASSERT_EQ(BuildCascadeViews(view, projection, onSphere(), splits, SIDE, 100.0f, grid, cascades), 4u);
		const Mat4 inverseView = view.Inverse();
		const f32 margin = uniform(0.0f, 30.0f);
		for (u32 i = 0; i < 4; ++i) {
			const Vec2 depths = CascadeReceiverDepths(splits, i);
			const RectI rect = ShadowReceiverRect(cascades[i].viewProjection, view, projection, depths, SIDE, margin);
			ASSERT_TRUE(rect.Left() >= 0 && rect.Top() >= 0 && rect.Right() <= static_cast<i32>(SIDE) && rect.Bottom() <= static_cast<i32>(SIDE));
			Vec2 low(side);
			Vec2 high(0.0f);
			for (u32 sample = 0; sample < 60; ++sample) {
				const bool corner = sample < 8;
				const f32 depth = corner ? ((sample & 4u) ? depths.y : Math::Max(depths.x, 0.1f)) : uniform(Math::Max(depths.x, 0.1f), depths.y);
				const Vec2 across = corner ? Vec2((sample & 1u) ? 1.0f : -1.0f, (sample & 2u) ? 1.0f : -1.0f) : Vec2(uniform(-1.0f, 1.0f), uniform(-1.0f, 1.0f));
				const Vec4 point = inverseView * Vec4(across.x * tanHalfY * aspect * depth, across.y * tanHalfY * depth, depth, 1.0f);
				const Vec4 clip = cascades[i].viewProjection * point;
				const Vec2 texel((0.5f + 0.5f * clip.x) * side, (0.5f - 0.5f * clip.y) * side);
				low = Vec2(Math::Min(low.x, texel.x), Math::Min(low.y, texel.y));
				high = Vec2(Math::Max(high.x, texel.x), Math::Max(high.y, texel.y));
			}
			auto fits = [&](i32 first, i32 end, f32 from, f32 to) {
				const f32 wantedFirst = Math::Clamp(from - margin, 0.0f, side);
				const f32 wantedEnd = Math::Clamp(to + margin, 0.0f, side);
				return static_cast<f32>(first) <= wantedFirst + 0.1f && static_cast<f32>(first) >= wantedFirst - 1.1f &&
					   static_cast<f32>(end) >= wantedEnd - 0.1f && static_cast<f32>(end) <= wantedEnd + 1.1f;
			};
			EXPECT_TRUE(fits(rect.Left(), rect.Right(), low.x, high.x)) << "config " << config << " cascade " << i;
			EXPECT_TRUE(fits(rect.Top(), rect.Bottom(), low.y, high.y)) << "config " << config << " cascade " << i;
			covered += static_cast<f32>(rect.size.x) * static_cast<f32>(rect.size.y) / (side * side);
			++rects;
		}
	}
	EXPECT_EQ(rects, 400u);
	EXPECT_LT(covered / static_cast<f32>(rects), 0.7f);
}

TEST(ShadowCasterCullingTest, ReceiverRectStaysInsideTile) {
	const Vec2 depths(1.0f, 10.0f);
	const RectI whole(0, 0, 256, 256);
	EXPECT_EQ(ShadowReceiverRect(OpenMap(), CameraView(), CameraProjection(), depths, 256, std::numeric_limits<f32>::infinity()), whole);
	EXPECT_EQ(ShadowReceiverRect(OpenMap(), CameraView(), CameraProjection(), depths, 256, 1000.0f), whole);
	EXPECT_NE(ShadowReceiverRect(OpenMap(), CameraView(), CameraProjection(), depths, 256, 1.0f), whole);
	Mat4 endless = CameraProjection();
	endless(2, 2) = 0.0f;
	EXPECT_NE(ShadowReceiverRect(OpenMap(), CameraView(), endless, depths, 256, 1.0f), whole);
	const Vec2 open(1.0f, std::numeric_limits<f32>::infinity());
	EXPECT_EQ(ShadowReceiverRect(OpenMap(), CameraView(), endless, open, 256, 1.0f), whole);
	Mat4 oblique = CameraProjection();
	oblique(2, 1) = -0.01f;
	EXPECT_EQ(ShadowReceiverRect(OpenMap(), CameraView(), oblique, depths, 256, 1.0f), whole);

	const Mat4 right = Mat4::OrthographicReverseZ(-3000.0f, -2000.0f, -2000.0f, 2000.0f, -2000.0f, 2000.0f);
	const RectI past = ShadowReceiverRect(right, CameraView(), CameraProjection(), depths, 256, 2.0f);
	EXPECT_EQ(past.Left(), 255);
	EXPECT_EQ(past.Right(), 256);
	const Mat4 left = Mat4::OrthographicReverseZ(2000.0f, 3000.0f, -2000.0f, 2000.0f, -2000.0f, 2000.0f);
	const RectI before = ShadowReceiverRect(left, CameraView(), CameraProjection(), depths, 256, 2.0f);
	EXPECT_EQ(before.Left(), 0);
	EXPECT_EQ(before.Right(), 1);
}

TEST(ShadowCasterCullingTest, ReceiverRoomFollowsMoves) {
	const Mat4 map = Mat4::OrthographicReverseZ(-10.0f, 10.0f, -10.0f, 10.0f, -20.0f, 40.0f);
	const auto room = [&](const Vec3& eye, const Mat4& projection) {
		return ShadowReceiverRoom(map, Mat4::LookAt(eye, eye + Vec3(0.0f, 0.0f, 1.0f)), projection, Vec2(1.0f, 10.0f), 256);
	};
	const f32 texels = 256.0f / 20.0f;
	const f32 reach = 10.0f * std::tan(30.0f * Math::DEG_TO_RAD);
	EXPECT_NEAR(room(Vec3::Zero(), CameraProjection()), (10.0f - reach) * texels, 0.1f);
	EXPECT_NEAR(room(Vec3(-2.0f, 0.0f, 0.0f), CameraProjection()), (8.0f - reach) * texels, 0.1f);
	EXPECT_NEAR(room(Vec3(0.0f, 6.0f, 0.0f), CameraProjection()), (4.0f - reach) * texels, 0.1f);
	EXPECT_NEAR(room(Vec3(0.0f, 0.0f, -20.0f), CameraProjection()), texels, 0.1f);
	EXPECT_NEAR(room(Vec3(0.0f, 0.0f, 32.0f), CameraProjection()), -2.0f * texels, 0.1f);
	Mat4 oblique = CameraProjection();
	oblique(2, 1) = -0.01f;
	EXPECT_EQ(room(Vec3::Zero(), oblique), -std::numeric_limits<f32>::infinity());
}

TEST(ShadowCasterCullingTest, BlendBandReachesNextCascade) {
	const std::filesystem::path shader = CookHarness::FindRepoDir("EngineAssets/Shaders/Shadows.hlsli");
	ASSERT_FALSE(shader.empty());
	std::ifstream file(shader);
	std::stringstream text;
	text << file.rdbuf();
	const std::string source = text.str();
	const std::string define = "#define SHALLTEAR_CASCADE_BLEND_FRACTION ";
	const size_t at = source.find(define);
	ASSERT_NE(at, std::string::npos);
	const f32 fraction = std::stof(source.substr(at + define.size()));
	ASSERT_GT(fraction, 0.0f);

	const CascadeSplits splits = SolveCascadeSplits(0.1f, 150.0f, 4, 6.0f);
	ASSERT_EQ(splits.count, 4u);
	const Vec2 first = CascadeReceiverDepths(splits, 0);
	EXPECT_TRUE(std::isinf(first.x) && first.x < 0.0f);
	EXPECT_EQ(first.y, splits.depths[1]);
	for (u32 i = 1; i < splits.count; ++i) {
		const f32 previousNear = i == 1 ? 0.0f : splits.depths[i - 1];
		const Vec2 depths = CascadeReceiverDepths(splits, i);
		EXPECT_FLOAT_EQ(depths.x, splits.depths[i] - (splits.depths[i] - previousNear) * fraction) << i;
		EXPECT_EQ(depths.y, splits.depths[i + 1]) << i;
	}
}
