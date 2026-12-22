#include "TestsPCH.h"

#include "Graphics/ShadowCascades.h"

#include "Shalltear/Core/Graphics/GraphicsProfile.h"

#include "Shalltear/Editor/EditorViewportOps.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <span>
#include <vector>

using namespace Shalltear;
using Shalltear::MAX_SHADOW_CASCADES;
using Shalltear::GraphicsInternal::BuildCascadeViews;
using Shalltear::GraphicsInternal::CascadeGrid;
using Shalltear::GraphicsInternal::CascadeSplits;
using Shalltear::GraphicsInternal::CascadeView;
using Shalltear::GraphicsInternal::SelectCascade;
using Shalltear::GraphicsInternal::SolveCascadeSplits;

namespace {

	constexpr f32 EDITOR_ASPECT = 16.0f / 9.0f;
	constexpr f32 CASTER_DISTANCE = 50.0f;

	f32 DefaultShadowDistance() {
		const GraphicsProfile profile;
		return profile.shadowDistance;
	}

	f32 DefaultFirstCascade() {
		const GraphicsProfile profile;
		return profile.shadowFirstCascadeDistance;
	}

	CascadeSplits DefaultSplits(f32 nearDepth, f32 shadowDistance, u32 count = 4) {
		return SolveCascadeSplits(nearDepth, shadowDistance, count, DefaultFirstCascade());
	}

	Mat4 EditorProjection() {
		return Mat4::PerspectiveReverseZ(EditorViewportOps::EDITOR_FOV_DEG, EDITOR_ASPECT,
										 EditorViewportOps::EDITOR_NEAR_PLANE, EditorViewportOps::EDITOR_FAR_PLANE);
	}

	Mat4 EditorView(f32 yawDegrees, const Vec3& position = Vec3::Zero()) {
		return Mat4::TRS(position, Quat::FromEuler(0.0f, yawDegrees, 0.0f), Vec3::One()).Inverse();
	}

	std::array<Vec4, 8> SliceCorners(const Mat4& projection, f32 sliceNear, f32 sliceFar) {
		const f32 tanHalfX = 1.0f / std::abs(projection(0, 0));
		const f32 tanHalfY = 1.0f / std::abs(projection(1, 1));
		std::array<Vec4, 8> corners{};
		for (u32 i = 0; i < 8; ++i) {
			const f32 depth = (i & 4) ? sliceFar : sliceNear;
			corners[i] = Vec4(((i & 1) ? 1.0f : -1.0f) * depth * tanHalfX,
							  ((i & 2) ? 1.0f : -1.0f) * depth * tanHalfY, depth, 1.0f);
		}
		return corners;
	}

	Vec3 SunToward(f32 elevationRad, f32 azimuthRad) {
		return Vec3(std::cos(elevationRad) * std::sin(azimuthRad), -std::sin(elevationRad), std::cos(elevationRad) * std::cos(azimuthRad));
	}

	f64 TexelCoordinate(const CascadeView& view, const Vec3& point, u32 axis) {
		f64 clip = static_cast<f64>(view.viewProjection(axis, 3));
		for (u32 k = 0; k < 3; ++k) {
			clip += static_cast<f64>(view.viewProjection(axis, k)) * static_cast<f64>(point[k]);
		}
		return clip * 1024.0;
	}

	struct GridSlide {
		f64 texels = 0.0;
		f64 allowed = 0.0;
	};

	std::vector<GridSlide> GridSlides(std::span<const Vec3> lights, std::span<const Vec3> cameras) {
		const Mat4 projection = EditorProjection();
		const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
		CascadeGrid grid;
		std::array<CascadeView, MAX_SHADOW_CASCADES> previous{};
		BuildCascadeViews(EditorView(0.0f, cameras[0]), projection, lights[0], splits, 2048, CASTER_DISTANCE, grid, previous);
		std::vector<GridSlide> slides;
		for (size_t frame = 1; frame < lights.size(); ++frame) {
			std::array<CascadeView, MAX_SHADOW_CASCADES> next{};
			BuildCascadeViews(EditorView(0.0f, cameras[frame]), projection, lights[frame], splits, 2048, CASTER_DISTANCE, grid, next);
			const Vec3 chord = lights[frame].Normalized() - lights[frame - 1].Normalized();
			const f64 turned = 2.0 * std::asin(std::min(1.0, 0.5 * static_cast<f64>(chord.Length())));
			for (u32 cascade = 0; cascade < splits.count; ++cascade) {
				const f64 texel = next[cascade].worldTexelSize;
				const f32 depth = 0.5f * (splits.depths[cascade] + splits.depths[cascade + 1]);
				for (const Vec3& offset : {Vec3(-0.25f * depth, -1.0f, depth), Vec3(0.0f, 0.0f, depth), Vec3(0.25f * depth, 1.0f, depth)}) {
					const Vec3 probe = cameras[frame - 1] + offset;
					f64 dx = TexelCoordinate(next[cascade], probe, 0) - TexelCoordinate(previous[cascade], probe, 0);
					f64 dy = TexelCoordinate(next[cascade], probe, 1) - TexelCoordinate(previous[cascade], probe, 1);
					dx -= std::round(dx);
					dy -= std::round(dy);
					GridSlide& slide = slides.emplace_back();
					slide.texels = std::sqrt(dx * dx + dy * dy);
					slide.allowed = turned * (static_cast<f64>((probe - cameras[frame]).Length()) + texel) / texel + 0.02;
				}
			}
			previous = next;
		}
		return slides;
	}

} // namespace

TEST(ShadowCascadeTest, DepthFitGrowsAtOnceShrinksLate) {
	GraphicsInternal::CascadeDepthFit fit;
	GraphicsInternal::UpdateCascadeDepthFit(fit, 0.0f);
	GraphicsInternal::UpdateCascadeDepthFit(fit, std::numeric_limits<f32>::infinity());
	EXPECT_EQ(fit.applied, 0.0f);

	GraphicsInternal::UpdateCascadeDepthFit(fit, 15.0f);
	const f32 near = fit.applied;
	EXPECT_NEAR(near, std::exp2(4.25f), 1e-3f);
	GraphicsInternal::UpdateCascadeDepthFit(fit, 16.0f);
	EXPECT_EQ(fit.applied, near);

	GraphicsInternal::UpdateCascadeDepthFit(fit, 100.0f);
	EXPECT_EQ(fit.applied, 128.0f);
	for (u32 frame = 0; frame < 29; ++frame) {
		GraphicsInternal::UpdateCascadeDepthFit(fit, 15.0f);
	}
	EXPECT_EQ(fit.applied, 128.0f);
	GraphicsInternal::UpdateCascadeDepthFit(fit, 100.0f);
	for (u32 frame = 0; frame < 29; ++frame) {
		GraphicsInternal::UpdateCascadeDepthFit(fit, 15.0f);
	}
	EXPECT_EQ(fit.applied, 128.0f);
	GraphicsInternal::UpdateCascadeDepthFit(fit, 15.0f);
	EXPECT_EQ(fit.applied, near);

	for (u32 frame = 0; frame < 30; ++frame) {
		GraphicsInternal::UpdateCascadeDepthFit(fit, 0.05f);
	}
	EXPECT_EQ(fit.applied, 1.0f);
}

TEST(ShadowCascadeTest, ObjectRadiusGrowsAtOnceShrinksLate) {
	const f32 step = std::exp2(0.25f);
	EXPECT_FLOAT_EQ(GraphicsInternal::ObjectShadowRadius(1.0f, 0.0f), 1.0f);
	const f32 grown = GraphicsInternal::ObjectShadowRadius(1.05f, 1.0f);
	EXPECT_NEAR(grown, step, 1e-5f);
	EXPECT_EQ(GraphicsInternal::ObjectShadowRadius(0.99f, grown), grown);
	EXPECT_NEAR(GraphicsInternal::ObjectShadowRadius(0.8f, grown), 1.0f / step, 1e-5f);
	EXPECT_GT(GraphicsInternal::ObjectShadowRadius(0.0f, 0.0f), 0.0f);
}

TEST(ShadowCascadeTest, ObjectViewHoldsAndFollowsSphere) {
	const Vec3 direction = Vec3(0.3f, -0.8f, 0.5f).Normalized();
	const Vec3 center(3.0f, 1.0f, -2.0f);
	constexpr u32 RESOLUTION = 512;
	constexpr f32 MARGIN = 4.0f;
	const f32 inner = 1.0f - 2.0f * MARGIN / static_cast<f32>(RESOLUTION);
	const CascadeView view = GraphicsInternal::BuildObjectShadowView(direction, center, 1.0f, MARGIN, 50.0f, RESOLUTION);
	EXPECT_NEAR(view.worldTexelSize, 2.0f / inner / static_cast<f32>(RESOLUTION), 1e-6f);

	auto project = [](const CascadeView& fitted, const Vec3& world) {
		const Vec4 clip = fitted.viewProjection * Vec4(world.x, world.y, world.z, 1.0f);
		return Vec3(clip.x / clip.w, clip.y / clip.w, clip.z / clip.w);
	};
	const Vec3 side = Vec3::Cross(direction, Vec3(0.0f, 1.0f, 0.0f)).Normalized();
	const Vec3 up = Vec3::Cross(side, direction).Normalized();
	const Vec3 axes[] = {side, side * -1.0f, up, up * -1.0f, direction, direction * -1.0f};
	for (const Vec3& axis : axes) {
		const Vec3 ndc = project(view, center + axis);
		EXPECT_LE(std::abs(ndc.x), inner + 1e-4f);
		EXPECT_LE(std::abs(ndc.y), inner + 1e-4f);
		EXPECT_GT(ndc.z, 0.0f);
		EXPECT_LT(ndc.z, 1.0f);
	}
	EXPECT_GT(project(view, center + direction * 45.0f).z, 0.0f);
	EXPECT_LT(project(view, center + direction * 60.0f).z, 0.0f);

	const Vec3 moved = center + Vec3(0.013f, -0.007f, 0.021f);
	const CascadeView follow = GraphicsInternal::BuildObjectShadowView(direction, moved, 1.0f, MARGIN, 50.0f, RESOLUTION);
	const Vec3 offset(0.4f, 0.2f, -0.3f);
	const Vec3 before = project(view, center + offset);
	const Vec3 after = project(follow, moved + offset);
	EXPECT_NEAR(before.x, after.x, 1e-4f);
	EXPECT_NEAR(before.y, after.y, 1e-4f);
}

TEST(ShadowCascadeTest, ObjectHalfSizeGivesMapTexel) {
	const Vec3 direction = Vec3(0.3f, -0.8f, 0.5f).Normalized();
	const f32 radii[] = {0.0f, 0.4f, 1.0f, 7.5f};
	const f32 margins[] = {0.0f, 4.0f, 300.0f};
	const u32 resolutions[] = {64, 512, 1024};
	for (const f32 radius : radii) {
		for (const f32 margin : margins) {
			for (const u32 resolution : resolutions) {
				const CascadeView view =
					GraphicsInternal::BuildObjectShadowView(direction, Vec3(1.0f, 2.0f, 3.0f), radius, margin, 50.0f, resolution);
				const f32 half = GraphicsInternal::ObjectShadowHalfSize(radius, margin, resolution);
				EXPECT_EQ(2.0f * half / static_cast<f32>(resolution), view.worldTexelSize) << radius << ' ' << margin << ' ' << resolution;
				EXPECT_GE(half, radius);
			}
		}
	}
}

TEST(ShadowCascadeTest, SplitsSpanRangeAndAscend) {
	for (u32 count = 1; count <= MAX_SHADOW_CASCADES; ++count) {
		const CascadeSplits splits = DefaultSplits(0.05f, DefaultShadowDistance(), count);
		ASSERT_EQ(splits.count, count);
		EXPECT_FLOAT_EQ(splits.depths[0], 0.05f);
		EXPECT_FLOAT_EQ(splits.depths[count], DefaultShadowDistance());
		for (u32 i = 0; i < count; ++i) {
			EXPECT_LT(splits.depths[i], splits.depths[i + 1]) << "cascade " << i << " of " << count;
		}
	}
}

TEST(ShadowCascadeTest, Cascade0EndsAtAuthoredDistance) {
	const f32 distance = DefaultShadowDistance();
	const f32 first = DefaultFirstCascade();
	for (u32 count = 2; count <= MAX_SHADOW_CASCADES; ++count) {
		const CascadeSplits splits = DefaultSplits(0.1f, distance, count);
		ASSERT_EQ(splits.count, count);
		EXPECT_NEAR(splits.depths[1], first, 1e-4f) << count << " cascades";
		const f32 ratio = std::pow(distance / first, 1.0f / static_cast<f32>(count - 1));
		for (u32 i = 1; i < count; ++i) {
			EXPECT_NEAR(splits.depths[i + 1] / splits.depths[i], ratio, 1e-4f) << "cascade " << i << " of " << count;
		}
	}
	EXPECT_FLOAT_EQ(first, 4.0f);
}

TEST(ShadowCascadeTest, TheNearPlaneMovesNoSplit) {
	const CascadeSplits editor = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance());
	const CascadeSplits camera = DefaultSplits(0.1f, DefaultShadowDistance());
	const CascadeSplits close = DefaultSplits(0.01f, DefaultShadowDistance());
	for (u32 i = 1; i <= camera.count; ++i) {
		EXPECT_FLOAT_EQ(editor.depths[i], camera.depths[i]) << "split " << i;
		EXPECT_FLOAT_EQ(close.depths[i], camera.depths[i]) << "split " << i;
	}
}

TEST(ShadowCascadeTest, BadFirstDistanceStillAscends) {
	const f32 distance = DefaultShadowDistance();
	const f32 typed[] = {0.0f, -3.0f, 0.1f, distance, distance * 4.0f, std::numeric_limits<f32>::quiet_NaN(),
						 std::numeric_limits<f32>::infinity()};
	for (f32 first : typed) {
		const CascadeSplits splits = SolveCascadeSplits(0.1f, distance, 4, first);
		ASSERT_EQ(splits.count, 4u);
		EXPECT_FLOAT_EQ(splits.depths[0], 0.1f);
		EXPECT_FLOAT_EQ(splits.depths[4], distance);
		for (u32 i = 0; i < splits.count; ++i) {
			EXPECT_LT(splits.depths[i], splits.depths[i + 1]) << "first " << first << ", cascade " << i;
		}
	}
	EXPECT_GT(SolveCascadeSplits(0.1f, distance, 4, distance * 4.0f).depths[1], distance * 0.95f);
}

TEST(ShadowCascadeTest, DegenerateInputsClamped) {
	EXPECT_EQ(DefaultSplits(0.05f, DefaultShadowDistance(), 0).count, 1u);
	EXPECT_EQ(DefaultSplits(0.05f, DefaultShadowDistance(), 99).count, MAX_SHADOW_CASCADES);

	const CascadeSplits behind = DefaultSplits(10.0f, 1.0f);
	for (u32 i = 0; i < behind.count; ++i) {
		EXPECT_LT(behind.depths[i], behind.depths[i + 1]);
	}
}

TEST(ShadowCascadeTest, ClipRangeSplitWastesMaps) {
	const CascadeSplits overClipRange =
		DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, EditorViewportOps::EDITOR_FAR_PLANE, 4);
	const CascadeSplits overShadowDistance =
		DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);

	const f32 clipLast = overClipRange.depths[4] - overClipRange.depths[3];
	EXPECT_GT(clipLast / EditorViewportOps::EDITOR_FAR_PLANE, 0.5f);

	EXPECT_FLOAT_EQ(overClipRange.depths[1], overShadowDistance.depths[1]);
	for (u32 i = 2; i <= 3; ++i) {
		EXPECT_GT(overClipRange.depths[i] / overShadowDistance.depths[i], 4.0f) << "split " << i;
	}

	for (u32 i = 0; i < 4; ++i) {
		const f32 span = overShadowDistance.depths[i + 1] - overShadowDistance.depths[i];
		EXPECT_GT(span / DefaultShadowDistance(), 0.02f) << "cascade " << i;
	}
	EXPECT_LT(overShadowDistance.depths[4] - overShadowDistance.depths[3], DefaultShadowDistance() * 0.75f);
}

TEST(ShadowCascadeTest, SelectCascadeMatchesSplits) {
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
	for (u32 i = 0; i < splits.count; ++i) {
		const f32 boundary = splits.depths[i + 1];
		EXPECT_EQ(SelectCascade(splits, boundary * 0.999f), i) << i;
		if (i + 1 < splits.count) {
			EXPECT_EQ(SelectCascade(splits, boundary * 1.001f), i + 1) << i;
		}
	}
	EXPECT_EQ(SelectCascade(splits, 0.0f), 0u);
	EXPECT_EQ(SelectCascade(splits, DefaultShadowDistance() * 1.01f), splits.count);
}

TEST(ShadowCascadeTest, CascadeMapsEncloseSlices) {
	const Mat4 projection = EditorProjection();
	const Mat4 view = EditorView(35.0f, Vec3(4.0f, 3.0f, -6.0f));
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
	const Vec3 lightDirection = Vec3(0.4f, -1.0f, 0.3f).Normalized();

	std::array<CascadeView, MAX_SHADOW_CASCADES> views{};
	CascadeGrid grid;
	ASSERT_EQ(BuildCascadeViews(view, projection, lightDirection, splits, 2048, CASTER_DISTANCE, grid, views), 4u);

	const Mat4 inverseView = view.Inverse();
	for (u32 i = 0; i < 4; ++i) {
		for (const Vec4& cornerView : SliceCorners(projection, splits.depths[i], splits.depths[i + 1])) {
			const Vec4 world = inverseView * cornerView;
			const Vec4 clip = views[i].viewProjection * Vec4(world.x, world.y, world.z, 1.0f);
			EXPECT_GE(clip.x, -1.0f) << "cascade " << i;
			EXPECT_LE(clip.x, 1.0f) << "cascade " << i;
			EXPECT_GE(clip.y, -1.0f) << "cascade " << i;
			EXPECT_LE(clip.y, 1.0f) << "cascade " << i;
			EXPECT_GE(clip.z, 0.0f) << "cascade " << i;
			EXPECT_LE(clip.z, 1.0f) << "cascade " << i;
		}
	}
}

TEST(ShadowCascadeTest, TurningCameraDoesNotResizeCascadesMap) {
	const Mat4 projection = EditorProjection();
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
	const Vec3 lightDirection = Vec3(0.4f, -1.0f, 0.3f).Normalized();

	std::array<CascadeView, MAX_SHADOW_CASCADES> reference{};
	CascadeGrid grid;
	BuildCascadeViews(EditorView(0.0f), projection, lightDirection, splits, 2048, CASTER_DISTANCE, grid, reference);

	for (f32 yaw : {17.0f, 45.0f, 90.0f, 133.0f, 271.0f}) {
		std::array<CascadeView, MAX_SHADOW_CASCADES> turned{};
		BuildCascadeViews(EditorView(yaw), projection, lightDirection, splits, 2048, CASTER_DISTANCE, grid, turned);
		for (u32 i = 0; i < 4; ++i) {
			EXPECT_NEAR(turned[i].worldTexelSize, reference[i].worldTexelSize, reference[i].worldTexelSize * 1e-4f) << "cascade " << i << ' ' << yaw;
		}
	}
}

TEST(ShadowCascadeTest, SubTexelSlideKeepsGrid) {
	const Mat4 projection = EditorProjection();
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
	const Vec3 lightDirection = Vec3(0.3f, -1.0f, 0.15f).Normalized();

	std::array<CascadeView, MAX_SHADOW_CASCADES> before{};
	CascadeGrid grid;
	BuildCascadeViews(EditorView(0.0f), projection, lightDirection, splits, 2048, CASTER_DISTANCE, grid, before);

	const Vec4 probe(3.0f, 0.5f, 12.0f, 1.0f);
	const Vec4 mapped = before[0].viewProjection * probe;

	const f32 nudge = before[0].worldTexelSize * 0.25f;
	std::array<CascadeView, MAX_SHADOW_CASCADES> after{};
	BuildCascadeViews(EditorView(0.0f, Vec3(nudge, 0.0f, 0.0f)), projection, lightDirection, splits, 2048,
					  CASTER_DISTANCE, grid, after);
	const Vec4 mappedAfter = after[0].viewProjection * probe;

	EXPECT_NEAR(mapped.x, mappedAfter.x, 1e-5f);
	EXPECT_NEAR(mapped.y, mappedAfter.y, 1e-5f);
}

TEST(ShadowCascadeTest, TurningLightPivotsGridOnCamera) {
	constexpr f32 ELEVATION = 35.0f * Math::DEG_TO_RAD;
	const f32 step = 1e-5f / std::cos(ELEVATION);
	for (const Vec3& place : {Vec3::Zero(), Vec3(192.0f, 0.0f, 160.0f)}) {
		std::vector<Vec3> lights;
		std::vector<Vec3> cameras;
		for (u32 frame = 0; frame < 5; ++frame) {
			lights.push_back(SunToward(ELEVATION, 0.5f + step * static_cast<f32>(frame)));
			cameras.push_back(place + Vec3(0.0f, 2.0f, 0.0f));
		}
		const std::vector<GridSlide> slides = GridSlides(lights, cameras);
		ASSERT_EQ(slides.size(), 4u * 4u * 3u);
		for (size_t i = 0; i < slides.size(); ++i) {
			EXPECT_LE(slides[i].texels, slides[i].allowed) << place.x << " m, slide " << i;
		}
	}
}

TEST(ShadowCascadeTest, SlidingCameraDoesNotDragGrid) {
	constexpr f32 ELEVATION = 35.0f * Math::DEG_TO_RAD;
	const f32 step = 1e-5f / std::cos(ELEVATION);
	std::vector<Vec3> lights;
	std::vector<Vec3> cameras;
	for (u32 frame = 0; frame < 5; ++frame) {
		lights.push_back(SunToward(ELEVATION, 0.5f + step * static_cast<f32>(frame)));
		cameras.push_back(Vec3(1.375e-3f * static_cast<f32>(frame), 2.0f, 0.0f));
	}
	const std::vector<GridSlide> slides = GridSlides(lights, cameras);
	ASSERT_EQ(slides.size(), 4u * 4u * 3u);
	for (size_t i = 0; i < slides.size(); ++i) {
		EXPECT_LE(slides[i].texels, slides[i].allowed) << "slide " << i;
	}
}

TEST(ShadowCascadeTest, ZenithSunTurnsGridOnlyWithLight) {
	constexpr f32 ELEVATION = 89.0f * Math::DEG_TO_RAD;
	const f32 step = 1e-5f / std::cos(ELEVATION);
	std::vector<Vec3> lights;
	std::vector<Vec3> cameras;
	for (u32 frame = 0; frame < 5; ++frame) {
		lights.push_back(SunToward(ELEVATION, 0.5f + step * static_cast<f32>(frame)));
		cameras.push_back(Vec3(0.0f, 2.0f, 0.0f));
	}
	const std::vector<GridSlide> slides = GridSlides(lights, cameras);
	ASSERT_EQ(slides.size(), 4u * 4u * 3u);
	for (size_t i = 0; i < slides.size(); ++i) {
		EXPECT_LE(slides[i].texels, slides[i].allowed) << "slide " << i;
	}
}

TEST(ShadowCascadeTest, GridDirectionStaysTheSame) {
	const Mat4 view = Mat4::LookAt(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, 1.0f));
	const Mat4 projection = Mat4::PerspectiveReverseZ(60.0f, 1.5f, 0.1f, 100.0f);
	const CascadeSplits splits = SolveCascadeSplits(0.1f, 50.0f, 1, 10.0f);
	std::mt19937 random(20261222);
	std::uniform_real_distribution<f32> pick(-1.0f, 1.0f);
	u32 unsettled = 0;
	for (u32 i = 0; i < 2000; ++i) {
		const Vec3 light(pick(random), pick(random), pick(random));
		CascadeGrid grid;
		CascadeView cascade;
		ASSERT_EQ(BuildCascadeViews(view, projection, light, splits, 1024, 100.0f, grid, {&cascade, 1}), 1u);
		const Vec3 direction = grid.direction;
		unsettled += direction.Normalized() == direction ? 0u : 1u;
		ASSERT_EQ(BuildCascadeViews(view, projection, direction, splits, 1024, 100.0f, grid, {&cascade, 1}), 1u);
		EXPECT_EQ(grid.direction, direction);
	}
	EXPECT_GT(unsettled, 100u);
}

TEST(ShadowCascadeTest, UnnormalizedDirectionMatches) {
	const Mat4 projection = EditorProjection();
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 4);
	const Vec3 authored(0.02f, -0.5f, 0.03f);

	std::array<CascadeView, MAX_SHADOW_CASCADES> asAuthored{};
	std::array<CascadeView, MAX_SHADOW_CASCADES> asNormalized{};
	CascadeGrid authoredGrid;
	CascadeGrid normalizedGrid;
	BuildCascadeViews(EditorView(0.0f), projection, authored, splits, 2048, CASTER_DISTANCE, authoredGrid, asAuthored);
	BuildCascadeViews(EditorView(0.0f), projection, authored.Normalized(), splits, 2048, CASTER_DISTANCE,
					  normalizedGrid, asNormalized);

	for (u32 i = 0; i < 4; ++i) {
		for (u32 row = 0; row < 4; ++row) {
			for (u32 column = 0; column < 4; ++column) {
				EXPECT_NEAR(asAuthored[i].viewProjection(row, column), asNormalized[i].viewProjection(row, column),
							1e-5f)
					<< "cascade " << i << " element (" << row << ", " << column << ")";
			}
		}
	}
}

TEST(ShadowCascadeTest, CascadeProjectionIsReverseZ) {
	const Mat4 projection = EditorProjection();
	const CascadeSplits splits = DefaultSplits(EditorViewportOps::EDITOR_NEAR_PLANE, DefaultShadowDistance(), 1);
	const Vec3 lightDirection = Vec3(0.0f, -1.0f, 0.0f);

	std::array<CascadeView, 1> views{};
	CascadeGrid grid;
	ASSERT_EQ(BuildCascadeViews(EditorView(0.0f), projection, lightDirection, splits, 1024, CASTER_DISTANCE, grid, views), 1u);

	const Vec4 nearer = views[0].viewProjection * Vec4(0.0f, 60.0f, 40.0f, 1.0f);
	const Vec4 farther = views[0].viewProjection * Vec4(0.0f, -60.0f, 40.0f, 1.0f);
	EXPECT_GT(nearer.z, farther.z);
	EXPECT_LE(nearer.z, 1.0f);
	EXPECT_GE(farther.z, 0.0f);
}

TEST(ShadowCascadeTest, CascadeTilesCoverAtlas) {
	constexpr u32 ATLAS = 2048;
	for (u32 count = 1; count <= MAX_SHADOW_CASCADES; ++count) {
		const u32 perAxis = GraphicsInternal::CascadeTilesPerAxis(count);
		const i32 expected = static_cast<i32>(ATLAS / perAxis);
		std::array<RectI, MAX_SHADOW_CASCADES> tiles{};
		for (u32 i = 0; i < count; ++i) {
			tiles[i] = GraphicsInternal::CascadeAtlasRect(i, ATLAS, count);
			EXPECT_EQ(tiles[i].size.x, expected) << "count " << count << " cascade " << i;
			EXPECT_EQ(tiles[i].size.y, expected);
			EXPECT_GE(tiles[i].Left(), 0);
			EXPECT_GE(tiles[i].Top(), 0);
			EXPECT_LE(tiles[i].Right(), static_cast<i32>(ATLAS));
			EXPECT_LE(tiles[i].Bottom(), static_cast<i32>(ATLAS));
		}
		for (u32 a = 0; a < count; ++a) {
			for (u32 b = a + 1; b < count; ++b) {
				EXPECT_FALSE(tiles[a].Intersects(tiles[b])) << "cascades " << a << " and " << b << ' ' << count;
			}
		}
	}
	EXPECT_EQ(GraphicsInternal::CascadeAtlasRect(0, ATLAS, 1).size.x, static_cast<i32>(ATLAS));
}

TEST(ShadowCascadeTest, AtlasMatrixMapsTopLeft) {
	constexpr u32 ATLAS = 1024;
	constexpr u32 COUNT = 4;
	const RectI tile = GraphicsInternal::CascadeAtlasRect(3, ATLAS, COUNT);
	ASSERT_EQ(tile.Left(), 512);
	ASSERT_EQ(tile.Top(), 512);

	const Mat4 atlasMatrix = GraphicsInternal::CascadeAtlasMatrix(Mat4::Identity(), tile, ATLAS);
	auto uvOf = [&](f32 clipX, f32 clipY) {
		const Vec4 uv = atlasMatrix * Vec4(clipX, clipY, 0.5f, 1.0f);
		return Vec2(uv.x, uv.y);
	};

	const Vec2 topLeft = uvOf(-1.0f, 1.0f);
	EXPECT_NEAR(topLeft.x, 0.5f, 1e-5f);
	EXPECT_NEAR(topLeft.y, 0.5f, 1e-5f);
	const Vec2 bottomRight = uvOf(1.0f, -1.0f);
	EXPECT_NEAR(bottomRight.x, 1.0f, 1e-5f);
	EXPECT_NEAR(bottomRight.y, 1.0f, 1e-5f);
	const Vec2 center = uvOf(0.0f, 0.0f);
	EXPECT_NEAR(center.x, 0.75f, 1e-5f);
	EXPECT_NEAR(center.y, 0.75f, 1e-5f);

	const Vec4 projected = atlasMatrix * Vec4(0.25f, -0.5f, 0.375f, 1.0f);
	EXPECT_NEAR(projected.z, 0.375f, 1e-6f);
	EXPECT_NEAR(projected.w, 1.0f, 1e-6f);
}
