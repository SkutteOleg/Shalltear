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
