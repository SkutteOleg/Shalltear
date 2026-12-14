#include "TestsPCH.h"

#include "TerrainEditFixtures.h"

#include "Shalltear/Core/Math/AnimationCurve.h"

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	using TerrainTools::StrokeOperation;

	constexpr f32 RADIUS = 8.0f;

	f64 StepsFor(const TerrainImpl::TerrainGrid& grid, f64 seconds, f32 radius = RADIUS) {
		return static_cast<f64>(TerrainTools::RAISE_RATE) * radius * seconds / grid.heightStep;
	}

	f64 Seconds(u32 dabs) {
		return static_cast<f64>(dabs) * static_cast<f64>(TerrainTools::DAB_SECONDS);
	}

	u8 Density(FlatTiles& tiles, u16 kind, i32 x, i32 z) {
		TerrainTools::Grid<u8> grid;
		str error;
		if (!tiles.Reader().ReadPlane(TerrainTools::SampleRect{x, z, x, z}, static_cast<u16>(TerrainTools::DETAIL_PLANE | kind), grid, error) ||
			grid.values.empty()) {
			return 0;
		}
		return grid.values[0];
	}

	std::unique_ptr<TerrainTools::TerrainStroke> PaintDetail(FlatTiles& tiles, StrokeOperation operation, u16 kind, f32 opacity, Vec2 at) {
		TerrainTools::StrokeParams params;
		params.detail = kind;
		auto stroke = tiles.Stroke(operation, RADIUS, opacity, params);
		stroke->Begin(at, 0.0);
		stroke->Hold(1.0);
		stroke->End();
		return stroke;
	}

} // anonymous namespace

TEST(TerrainEditOpsTest, FootprintOfADisc) {
	TerrainTools::BrushShape brush;
	TerrainTools::Footprint print;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	ASSERT_EQ(print.width, 17u);
	ASSERT_EQ(print.height, 17u);
	EXPECT_EQ(print.x, -8);
	EXPECT_EQ(print.z, -8);
	EXPECT_FLOAT_EQ(print.At(0, 0), 1.0f);
	EXPECT_NEAR(print.At(4, 0), 0.5f, 0.01f);
	EXPECT_NEAR(print.At(0, -4), 0.5f, 0.01f);
	EXPECT_FLOAT_EQ(print.At(8, 0), 0.0f);
	EXPECT_FLOAT_EQ(print.At(8, 8), 0.0f);
	EXPECT_FLOAT_EQ(print.At(20, 0), 0.0f);
	for (i32 z = -8; z <= 8; ++z) {
		for (i32 x = -8; x <= 8; ++x) {
			EXPECT_FLOAT_EQ(print.At(x, z), print.At(-x, -z));
			EXPECT_FLOAT_EQ(print.At(x, z), print.At(z, x));
		}
	}
}

TEST(TerrainEditOpsTest, FootprintIsCachedUntilItChanges) {
	TerrainTools::BrushShape brush;
	brush.identity = 7;
	TerrainTools::FootprintCache cache;
	cache.Get(brush, RADIUS, 0.0f);
	cache.Get(brush, RADIUS, 0.0f);
	EXPECT_EQ(cache.GetBuilds(), 1u);
	cache.Get(brush, 9.0f, 0.0f);
	EXPECT_EQ(cache.GetBuilds(), 2u);
	cache.Get(brush, 9.0f, 0.5f);
	EXPECT_EQ(cache.GetBuilds(), 3u);
	brush.identity = 8;
	EXPECT_EQ(cache.Get(brush, 9.0f, 0.5f).width, 19u);
	EXPECT_EQ(cache.GetBuilds(), 4u);
	cache.Get(brush, 9.0f, 0.5f);
	EXPECT_EQ(cache.GetBuilds(), 4u);
}

TEST(TerrainEditOpsTest, MaskIsRemappedAndInverted) {
	const AnimationCurve flat{{Keyframe{.time = 0.0f, .value = 1.0f}, Keyframe{.time = 1.0f, .value = 1.0f}}, GetMemoryResource(MemTag::Scene)};
	const u8 dim[4] = {51, 51, 51, 51};
	const u8 bright[4] = {230, 230, 230, 230};
	TerrainTools::BrushShape brush;
	brush.mask = dim;
	brush.maskSide = 2;
	brush.falloff = &flat;
	TerrainTools::Footprint print;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	EXPECT_NEAR(print.At(0, 0), 0.2f, 0.002f);
	brush.remapMin = 0.1f;
	brush.remapMax = 0.5f;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	EXPECT_NEAR(print.At(0, 0), 0.25f, 0.002f);
	brush.invert = true;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	EXPECT_NEAR(print.At(0, 0), 0.75f, 0.002f);
	brush.invert = false;
	brush.mask = bright;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	EXPECT_FLOAT_EQ(print.At(0, 0), 1.0f);
	brush.radiusScale = 0.25f;
	TerrainTools::MakeFootprint(brush, RADIUS, 0.0f, print);
	EXPECT_FLOAT_EQ(print.At(6, 0), 0.0f);
	EXPECT_FLOAT_EQ(print.At(1, 0), 1.0f);
}

TEST(TerrainEditOpsTest, RaiseAddsUnderTheBrush) {
	FlatTiles tiles("edit_raise", 1, 1);
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(1.001);
	stroke->End();
	EXPECT_EQ(stroke->GetDabCount(), 61u);
	EXPECT_NEAR(static_cast<f64>(tiles.Sample(128, 128)) - FLAT_SAMPLE, StepsFor(tiles.Grid(), Seconds(61)), 2.0);
	EXPECT_GT(tiles.Sample(132, 128), FLAT_SAMPLE);
	EXPECT_LT(tiles.Sample(132, 128), tiles.Sample(128, 128));
	EXPECT_EQ(tiles.Sample(137, 128), FLAT_SAMPLE);
	EXPECT_EQ(tiles.Sample(128, 140), FLAT_SAMPLE);
	EXPECT_TRUE(tiles.Hot()->IsHot(0, 0));
}

TEST(TerrainEditOpsTest, ShiftLowers) {
	FlatTiles tiles("edit_lower", 1, 1);
	auto stroke = tiles.Stroke(StrokeOperation::Lower, RADIUS, 1.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(0.501);
	stroke->End();
	EXPECT_NEAR(static_cast<f64>(FLAT_SAMPLE) - tiles.Sample(128, 128), StepsFor(tiles.Grid(), Seconds(31)), 2.0);
	EXPECT_LT(tiles.Sample(132, 128), FLAT_SAMPLE);
}

TEST(TerrainEditOpsTest, WeakBrushStillMoves) {
	FlatTiles tiles("edit_weak", 1, 1);
	const f32 opacity = static_cast<f32>(0.1 / StepsFor(tiles.Grid(), Seconds(1)));
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, opacity);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(Seconds(99) + 1e-4);
	stroke->End();
	EXPECT_EQ(stroke->GetDabCount(), 100u);
	EXPECT_NEAR(static_cast<f64>(tiles.Sample(128, 128)) - FLAT_SAMPLE, 10.0, 1.0);
}

TEST(TerrainEditOpsTest, DabOverATileEdgeEditsBoth) {
	FlatTiles tiles("edit_edge", 2, 1);
	const i32 edge = tiles.Cells();
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	stroke->Begin(Vec2(static_cast<f32>(edge), 128.0f), 0.0);
	stroke->Hold(0.251);
	stroke->End();
	ASSERT_TRUE(tiles.Hot()->IsHot(0, 0));
	ASSERT_TRUE(tiles.Hot()->IsHot(1, 0));
	const TerrainTools::HotTile* left = tiles.Hot()->Find(0, 0);
	const TerrainTools::HotTile* right = tiles.Hot()->Find(1, 0);
	const size_t side = TerrainImpl::TileSamples(tiles.Grid().tilePages);
	for (size_t z = 0; z < side; ++z) {
		EXPECT_EQ(left->data->heights[z * side + side - 1], right->data->heights[z * side]);
	}
	EXPECT_GT(left->data->heights[128 * side + side - 1], FLAT_SAMPLE);
	EXPECT_GT(tiles.Sample(edge - 4, 128), FLAT_SAMPLE);
	EXPECT_GT(tiles.Sample(edge + 4, 128), FLAT_SAMPLE);
	EXPECT_EQ(tiles.Sample(edge - 4, 128), tiles.Sample(edge + 4, 128));
}

TEST(TerrainEditOpsTest, SetHeightReachesTheTarget) {
	FlatTiles tiles("edit_set", 1, 1);
	TerrainTools::StrokeParams params;
	params.target = FLAT_SAMPLE + 1000.0f;
	auto stroke = tiles.Stroke(StrokeOperation::SetHeight, RADIUS, 1.0f, params);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(TerrainTools::SET_HEIGHT_HALF_SECONDS - TerrainTools::DAB_SECONDS + 1e-4);
	EXPECT_NEAR(static_cast<f64>(tiles.Sample(128, 128)) - FLAT_SAMPLE, 500.0, 1.0);
	stroke->Hold(2.0);
	stroke->End();
	EXPECT_NEAR(static_cast<f64>(tiles.Sample(128, 128)), FLAT_SAMPLE + 1000.0, 1.0);
	EXPECT_GT(tiles.Sample(132, 128), FLAT_SAMPLE);
	EXPECT_EQ(tiles.Sample(137, 128), FLAT_SAMPLE);
}

TEST(TerrainEditOpsTest, SetHeightLocalAddsTheBase) {
	FlatTiles tiles("edit_set_local", 1, 1);
	const TerrainImpl::TerrainGrid& grid = tiles.Grid();
	EXPECT_FLOAT_EQ(TerrainTools::TargetSteps(grid, 10.0f, 0.0f, true), TerrainTools::StepsOf(grid, 10.0f));
	EXPECT_FLOAT_EQ(TerrainTools::TargetSteps(grid, 15.0f, 5.0f, false), TerrainTools::StepsOf(grid, 10.0f));
	EXPECT_FLOAT_EQ(TerrainTools::TargetSteps(grid, 15.0f, 5.0f, true), TerrainTools::StepsOf(grid, 15.0f));
	EXPECT_FLOAT_EQ(TerrainTools::StepsOf(grid, 0.0f), static_cast<f32>(FLAT_SAMPLE));
	TerrainTools::StrokeParams params;
	params.target = TerrainTools::TargetSteps(grid, 10.0f, 0.0f, true);
	auto stroke = tiles.Stroke(StrokeOperation::SetHeight, RADIUS, 1.0f, params);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->Hold(2.0);
	stroke->End();
	EXPECT_NEAR(TerrainTools::MetersOf(grid, tiles.Sample(128, 128)), 10.0f, grid.heightStep);
}

TEST(TerrainEditOpsTest, ShiftClickSamplesTheHeight) {
	FlatTiles tiles("edit_sample", 1, 1, 1.0f / 128.0f, true);
	f32 steps = 0.0f;
	ASSERT_TRUE(TerrainTools::HeightAt(tiles.Reader(), Vec2(100.0f, 60.0f), steps));
	EXPECT_FLOAT_EQ(steps, static_cast<f32>(PatternSample(100, 60)));
	ASSERT_TRUE(TerrainTools::HeightAt(tiles.Reader(), Vec2(100.5f, 60.0f), steps));
	EXPECT_FLOAT_EQ(steps, 0.5f * (static_cast<f32>(PatternSample(100, 60)) + static_cast<f32>(PatternSample(101, 60))));
	EXPECT_FALSE(TerrainTools::HeightAt(tiles.Reader(), Vec2(-40.0f, 60.0f), steps));
	ASSERT_TRUE(TerrainTools::HeightAt(tiles.Reader(), Vec2(100.0f, 60.0f), steps));
	TerrainTools::StrokeParams params;
	params.target = steps;
	auto stroke = tiles.Stroke(StrokeOperation::SetHeight, 0.5f, 1.0f, params);
	stroke->Begin(Vec2(100.0f, 60.0f), 0.0);
	stroke->Hold(1.0);
	stroke->End();
	EXPECT_EQ(tiles.Sample(100, 60), PatternSample(100, 60));
}

TEST(TerrainEditOpsTest, FlattenTileIsOneStep) {
	FlatTiles tiles("edit_flatten", 2, 1, 1.0f / 128.0f, true);
	const i32 cells = tiles.Cells();
	auto stroke = tiles.Stroke(StrokeOperation::SetHeight, RADIUS, 1.0f);
	ASSERT_TRUE(stroke->FillTile(0, 0, 20000.0f));
	EXPECT_FALSE(stroke->IsActive());
	EXPECT_EQ(tiles.Sample(0, 0), 20000);
	EXPECT_EQ(tiles.Sample(cells / 2, cells / 3), 20000);
	EXPECT_EQ(tiles.Sample(cells, 17), 20000);
	EXPECT_EQ(tiles.Sample(cells + 1, 17), PatternSample(cells + 1, 17));
	const TerrainTools::HotTile* right = tiles.Hot()->Find(1, 0);
	ASSERT_NE(right, nullptr);
	EXPECT_EQ(right->data->heights[17 * TerrainImpl::TileSamples(tiles.Grid().tilePages)], 20000);
	TerrainTools::StrokeUndo& undo = stroke->GetUndo();
	ASSERT_FALSE(undo.IsEmpty());
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), undo, error)) << error;
	for (i32 z = 0; z <= cells; z += 7) {
		for (i32 x = 0; x <= cells + 1; x += 5) {
			EXPECT_EQ(tiles.Sample(x, z), PatternSample(x, z)) << x << ", " << z;
		}
	}
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), undo, error)) << error;
	EXPECT_EQ(tiles.Sample(cells / 2, cells / 3), 20000);
}

namespace {

	void RaiseBump(FlatTiles& tiles, Vec2 at, f32 radius, f64 seconds) {
		auto bump = tiles.Stroke(StrokeOperation::Raise, radius, 1.0f);
		bump->Begin(at, 0.0);
		bump->Hold(seconds);
		bump->End();
	}

} // anonymous namespace

TEST(TerrainEditOpsTest, SmoothLowersAPeak) {
	FlatTiles tiles("edit_smooth", 1, 1);
	RaiseBump(tiles, Vec2(128.0f, 128.0f), RADIUS, 1.0);
	const f64 peak = static_cast<f64>(tiles.Sample(128, 128)) - FLAT_SAMPLE;
	ASSERT_GT(peak, 200.0);
	auto smooth = tiles.Stroke(StrokeOperation::Smooth, RADIUS, 1.0f);
	smooth->Begin(Vec2(128.0f, 128.0f), 0.0);
	smooth->Hold(TerrainTools::SMOOTH_HALF_SECONDS);
	smooth->End();
	const f64 after = static_cast<f64>(tiles.Sample(128, 128)) - FLAT_SAMPLE;
	EXPECT_LT(after, peak * 0.6);
	EXPECT_GT(after, peak * 0.4);
	EXPECT_EQ(tiles.Sample(128 + 2 * static_cast<i32>(RADIUS), 128), FLAT_SAMPLE);
}

TEST(TerrainEditOpsTest, BlurDirectionFillsPitsOnly) {
	FlatTiles tiles("edit_blur", 1, 1);
	RaiseBump(tiles, Vec2(124.0f, 128.0f), 3.0f, 1.0);
	auto pit = tiles.Stroke(StrokeOperation::Lower, 3.0f, 1.0f);
	pit->Begin(Vec2(134.0f, 128.0f), 0.0);
	pit->Hold(1.0);
	pit->End();
	const u16 peak = tiles.Sample(124, 128);
	const u16 bottom = tiles.Sample(134, 128);
	ASSERT_GT(peak, FLAT_SAMPLE + 50);
	ASSERT_LT(bottom, FLAT_SAMPLE - 50);

	TerrainTools::StrokeParams fill;
	fill.blurDirection = 1.0f;
	auto filling = tiles.Stroke(StrokeOperation::Smooth, 12.0f, 1.0f, fill);
	filling->Begin(Vec2(129.0f, 128.0f), 0.0);
	filling->Hold(0.5);
	filling->End();
	EXPECT_EQ(tiles.Sample(124, 128), peak);
	EXPECT_GT(tiles.Sample(134, 128), bottom);

	TerrainTools::StrokeParams lower;
	lower.blurDirection = -1.0f;
	const u16 filled = tiles.Sample(134, 128);
	auto lowering = tiles.Stroke(StrokeOperation::Smooth, 12.0f, 1.0f, lower);
	lowering->Begin(Vec2(129.0f, 128.0f), 0.0);
	lowering->Hold(0.5);
	lowering->End();
	EXPECT_LT(tiles.Sample(124, 128), peak);
	EXPECT_EQ(tiles.Sample(134, 128), filled);
}

TEST(TerrainEditOpsTest, StampAddsItsShapeOnce) {
	FlatTiles tiles("edit_stamp", 1, 1);
	TerrainTools::StrokeParams params;
	params.stampHeight = 1000.0f;
	params.stampBase = FLAT_SAMPLE;
	params.maxToAdd = 1.0f;
	auto stamp = tiles.Stroke(StrokeOperation::Stamp, RADIUS, 1.0f, params);
	stamp->Begin(Vec2(128.0f, 128.0f), 0.0);
	stamp->MoveTo(Vec2(140.0f, 128.0f), 0.5);
	stamp->Hold(1.0);
	stamp->End();
	EXPECT_EQ(stamp->GetDabCount(), 1u);
	EXPECT_EQ(tiles.Sample(128, 128), FLAT_SAMPLE + 1000);
	EXPECT_NEAR(static_cast<f64>(tiles.Sample(132, 128)) - FLAT_SAMPLE, 500.0, 10.0);
	EXPECT_EQ(tiles.Sample(140, 128), FLAT_SAMPLE);
}

TEST(TerrainEditOpsTest, StampSubtract) {
	FlatTiles tiles("edit_stamp_down", 1, 1);
	TerrainTools::StrokeParams params;
	params.stampHeight = 1000.0f;
	params.stampBase = FLAT_SAMPLE;
	params.subtract = true;
	auto stamp = tiles.Stroke(StrokeOperation::Stamp, RADIUS, 0.5f, params);
	stamp->Begin(Vec2(128.0f, 128.0f), 0.0);
	stamp->End();
	EXPECT_EQ(tiles.Sample(128, 128), FLAT_SAMPLE - 500);
}

TEST(TerrainEditOpsTest, StampMaxKeepsHigherGround) {
	FlatTiles tiles("edit_stamp_max", 1, 1);
	RaiseBump(tiles, Vec2(126.0f, 128.0f), 2.0f, 2.0);
	const u16 hill = tiles.Sample(126, 128);
	ASSERT_GT(hill, FLAT_SAMPLE + 100);
	TerrainTools::StrokeParams params;
	params.stampHeight = 100.0f;
	params.stampBase = FLAT_SAMPLE;
	params.maxToAdd = 0.0f;
	auto stamp = tiles.Stroke(StrokeOperation::Stamp, RADIUS, 1.0f, params);
	stamp->Begin(Vec2(128.0f, 128.0f), 0.0);
	stamp->End();
	EXPECT_EQ(tiles.Sample(126, 128), hill);
	EXPECT_EQ(tiles.Sample(128, 132), FLAT_SAMPLE + 50);
	EXPECT_EQ(tiles.Sample(128, 128), FLAT_SAMPLE + 100);
}

TEST(TerrainEditOpsTest, HoleUnderTheBrush) {
	FlatTiles tiles("edit_hole", 1, 1);
	auto paint = tiles.Stroke(StrokeOperation::PaintHoles, RADIUS, 1.0f);
	paint->Begin(Vec2(128.0f, 128.0f), 0.0);
	paint->Hold(1.0);
	paint->End();
	const TerrainTools::HotTile* tile = tiles.Hot()->Find(0, 0);
	ASSERT_NE(tile, nullptr);
	ASSERT_FALSE(tile->data->holes.empty());
	const size_t side = TerrainImpl::TileSamples(tiles.Grid().tilePages);
	const auto hole = [&](i32 x, i32 z) { return tile->data->holes[static_cast<size_t>(z) * side + static_cast<size_t>(x)]; };
	EXPECT_EQ(hole(128, 128), 255);
	EXPECT_EQ(hole(131, 128), 255);
	EXPECT_EQ(hole(133, 128), 0);
	EXPECT_EQ(hole(128, 140), 0);
	EXPECT_EQ(tiles.Sample(128, 128), FLAT_SAMPLE);
	EXPECT_NE(paint->GetBounds().planes & TerrainImpl::EDIT_WEIGHTS, 0);

	auto weak = tiles.Stroke(StrokeOperation::PaintHoles, RADIUS, 0.4f);
	weak->Begin(Vec2(100.0f, 100.0f), 0.0);
	weak->Hold(2.0);
	weak->End();
	EXPECT_EQ(hole(100, 100), 0);
}

TEST(TerrainEditOpsTest, ShiftFillsAHole) {
	FlatTiles tiles("edit_fill", 1, 1);
	auto paint = tiles.Stroke(StrokeOperation::PaintHoles, RADIUS, 1.0f);
	paint->Begin(Vec2(128.0f, 128.0f), 0.0);
	paint->End();
	ASSERT_FALSE(tiles.Hot()->Find(0, 0)->data->holes.empty());
	auto fill = tiles.Stroke(StrokeOperation::FillHoles, RADIUS * 2.0f, 1.0f);
	fill->Begin(Vec2(128.0f, 128.0f), 0.0);
	fill->End();
	EXPECT_TRUE(tiles.Hot()->Find(0, 0)->data->holes.empty());
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), fill->GetUndo(), error)) << error;
	EXPECT_FALSE(tiles.Hot()->Find(0, 0)->data->holes.empty());
}

TEST(TerrainEditOpsTest, DetailDensityUnderAStroke) {
	FlatTiles tiles("edit_detail", 1, 1);
	TerrainTools::StrokeParams params;
	params.detail = 2;
	auto stroke = tiles.Stroke(StrokeOperation::PaintDetail, RADIUS, 1.0f, params);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->End();
	EXPECT_EQ(Density(tiles, 2, 128, 128), 255);
	EXPECT_GT(Density(tiles, 2, 132, 128), 0);
	EXPECT_LT(Density(tiles, 2, 132, 128), 255);
	EXPECT_EQ(Density(tiles, 2, 140, 128), 0);
	EXPECT_EQ(Density(tiles, 1, 128, 128), 0);
	EXPECT_EQ(tiles.Sample(128, 128), FLAT_SAMPLE);
	EXPECT_NE(stroke->GetBounds().planes & TerrainImpl::EDIT_DETAILS, 0);
	EXPECT_EQ(stroke->GetBounds().planes & (TerrainImpl::EDIT_HEIGHTS | TerrainImpl::EDIT_WEIGHTS), 0);
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), stroke->GetUndo(), error)) << error;
	EXPECT_EQ(Density(tiles, 2, 128, 128), 0);
}

TEST(TerrainEditOpsTest, DetailCeiling) {
	FlatTiles tiles("edit_detail_ceiling", 1, 1);
	for (u32 round = 0; round < 3; ++round) {
		PaintDetail(tiles, StrokeOperation::PaintDetail, 0, 0.5f, Vec2(128.0f, 128.0f));
	}
	EXPECT_EQ(Density(tiles, 0, 128, 128), 128);
	PaintDetail(tiles, StrokeOperation::PaintDetail, 0, 0.25f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(Density(tiles, 0, 128, 128), 128);
	PaintDetail(tiles, StrokeOperation::PaintDetail, 0, 1.0f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(Density(tiles, 0, 128, 128), 255);
}

TEST(TerrainEditOpsTest, ShiftErasesTheKind) {
	FlatTiles tiles("edit_detail_shift", 1, 1);
	PaintDetail(tiles, StrokeOperation::PaintDetail, 0, 1.0f, Vec2(128.0f, 128.0f));
	PaintDetail(tiles, StrokeOperation::PaintDetail, 1, 1.0f, Vec2(128.0f, 128.0f));
	const auto erase = PaintDetail(tiles, StrokeOperation::EraseDetail, 0, 1.0f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(Density(tiles, 0, 128, 128), 0);
	EXPECT_EQ(Density(tiles, 1, 128, 128), 255);
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), erase->GetUndo(), error)) << error;
	EXPECT_EQ(Density(tiles, 0, 128, 128), 255);
	PaintDetail(tiles, StrokeOperation::EraseDetail, 0, 0.5f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(Density(tiles, 0, 128, 128), 128);
}

TEST(TerrainEditOpsTest, ControlErasesEachKind) {
	FlatTiles tiles("edit_detail_control", 1, 1);
	PaintDetail(tiles, StrokeOperation::PaintDetail, 0, 1.0f, Vec2(128.0f, 128.0f));
	PaintDetail(tiles, StrokeOperation::PaintDetail, 3, 1.0f, Vec2(128.0f, 128.0f));
	const u8 ring = Density(tiles, 3, 132, 128);
	ASSERT_GT(ring, 0);
	const auto erase = PaintDetail(tiles, StrokeOperation::EraseDetails, 0, 1.0f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(Density(tiles, 0, 128, 128), 0);
	EXPECT_EQ(Density(tiles, 3, 128, 128), 0);
	EXPECT_LT(Density(tiles, 0, 132, 128), ring);
	EXPECT_LT(Density(tiles, 3, 132, 128), ring);
	EXPECT_GT(Density(tiles, 3, 132, 128), 0);
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), erase->GetUndo(), error)) << error;
	EXPECT_EQ(Density(tiles, 0, 128, 128), 255);
	EXPECT_EQ(Density(tiles, 3, 132, 128), ring);
}
