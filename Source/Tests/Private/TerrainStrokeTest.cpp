#include "TestsPCH.h"

#include "TerrainEditFixtures.h"

#include "Derive/Derive.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	using TerrainTools::StrokeOperation;

	constexpr f32 RADIUS = 8.0f;

	Vec2 PathAt(f64 time) {
		return Vec2(static_cast<f32>(100.0 + 56.0 * time), 128.0f);
	}

	void DrivePath(TerrainTools::TerrainStroke& stroke, u32 rate) {
		stroke.Begin(PathAt(0.0), 0.0);
		for (u32 frame = 1; frame <= rate; ++frame) {
			const f64 time = static_cast<f64>(frame) / static_cast<f64>(rate) + 1e-6;
			stroke.MoveTo(PathAt(time), time);
		}
		stroke.End();
	}

	i32 Rise(FlatTiles& tiles, i32 x, i32 z) {
		return static_cast<i32>(tiles.Sample(x, z)) - static_cast<i32>(FLAT_SAMPLE);
	}

} // anonymous namespace

TEST(TerrainStrokeTest, SameAtThirtyAndTwoHundredForty) {
	FlatTiles slow("stroke_30", 1, 1);
	FlatTiles fast("stroke_240", 1, 1);
	auto first = slow.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	auto second = fast.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	DrivePath(*first, 30);
	DrivePath(*second, 240);
	EXPECT_EQ(first->GetDabCount(), 61u);
	EXPECT_EQ(second->GetDabCount(), 61u);
	const TerrainTools::HotTile* a = slow.Hot()->Find(0, 0);
	const TerrainTools::HotTile* b = fast.Hot()->Find(0, 0);
	ASSERT_TRUE(a && b);
	i32 worst = 0;
	u32 moved = 0;
	for (size_t at = 0; at < a->data->heights.size(); ++at) {
		worst = std::max(worst, std::abs(static_cast<i32>(a->data->heights[at]) - static_cast<i32>(b->data->heights[at])));
		moved += a->data->heights[at] != FLAT_SAMPLE ? 1u : 0u;
	}
	EXPECT_LE(worst, 1);
	EXPECT_GT(moved, 1000u);
	EXPECT_GT(Rise(slow, 128, 128), 20);
}

TEST(TerrainStrokeTest, FastCursorFillsThePath) {
	FlatTiles tiles("stroke_fast", 1, 1, 1.0f / 8192.0f);
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	stroke->Begin(Vec2(40.0f, 128.0f), 0.0);
	stroke->MoveTo(Vec2(216.0f, 128.0f), 1.0 / 60.0);
	stroke->End();
	EXPECT_GE(stroke->GetDabCount(), 88u);
	u32 flat = 0;
	for (i32 x = 40; x <= 216; ++x) {
		flat += Rise(tiles, x, 128) <= 0 ? 1u : 0u;
	}
	EXPECT_EQ(flat, 0u);
}

TEST(TerrainStrokeTest, HeldCursorKeepsRaising) {
	FlatTiles tiles("stroke_held", 1, 1);
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 10.0);
	const i32 first = Rise(tiles, 128, 128);
	stroke->Hold(10.501);
	const i32 half = Rise(tiles, 128, 128);
	stroke->Hold(11.001);
	const i32 whole = Rise(tiles, 128, 128);
	stroke->End();
	EXPECT_EQ(stroke->GetDabCount(), 61u);
	EXPECT_GT(first, 0);
	EXPECT_GT(half, first * 20);
	EXPECT_NEAR(whole - half, half - first, 6);
}

TEST(TerrainStrokeTest, CancelRestores) {
	FlatTiles tiles("stroke_cancel", 2, 1, 1.0f / 128.0f, true);
	const i32 edge = tiles.Cells();
	auto stroke = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	stroke->Begin(Vec2(static_cast<f32>(edge - 40), 100.0f), 0.0);
	stroke->MoveTo(Vec2(static_cast<f32>(edge + 40), 140.0f), 0.5);
	stroke->Hold(0.8);
	ASSERT_GT(tiles.Sample(edge, 120), PatternSample(edge, 120));
	stroke->Cancel();
	EXPECT_FALSE(stroke->IsActive());
	EXPECT_TRUE(stroke->GetUndo().IsEmpty());
	const i32 cells = tiles.Cells();
	for (i32 tileX = 0; tileX < 2; ++tileX) {
		const TerrainTools::HotTile* hot = tiles.Hot()->Find(tileX, 0);
		ASSERT_NE(hot, nullptr);
		const u32 side = tiles.Hot()->GetSide();
		u32 wrong = 0;
		for (u32 z = 0; z < side; ++z) {
			for (u32 x = 0; x < side; ++x) {
				wrong += hot->data->heights[static_cast<size_t>(z) * side + x] != PatternSample(tileX * cells + static_cast<i32>(x), static_cast<i32>(z)) ? 1u : 0u;
			}
		}
		EXPECT_EQ(wrong, 0u) << "tile " << tileX;
	}
	EXPECT_EQ(tiles.Sample(edge, 120), PatternSample(edge, 120));
}

TEST(TerrainStrokeTest, EndLeavesExactPatches) {
	FlatTiles tiles("stroke_patches", 1, 1);
	const auto wrongErrors = [&tiles]() {
		const TerrainTools::HotTile* tile = tiles.Hot()->Find(0, 0);
		TerrainTools::TilePatches exact;
		TerrainTools::DeriveTilePatches(tile->data->heights, tiles.Grid().tilePages, exact);
		u32 wrong = 0;
		for (u32 level = 0; level < exact.levelCount; ++level) {
			for (size_t at = 0; at < exact.levels[level].size(); ++at) {
				const TerrainImpl::PageNode& got = tile->data->patches.levels[level][at];
				const TerrainImpl::PageNode& want = exact.levels[level][at];
				EXPECT_EQ(got.lowest, want.lowest);
				EXPECT_EQ(got.highest, want.highest);
				EXPECT_GE(got.error, want.error);
				wrong += got.error != want.error ? 1u : 0u;
			}
		}
		return wrong;
	};
	auto raise = tiles.Stroke(StrokeOperation::Raise, RADIUS, 1.0f);
	raise->Begin(Vec2(100.0f, 100.0f), 0.0);
	raise->Hold(1.0);
	raise->End();
	EXPECT_EQ(wrongErrors(), 0u);
	auto lower = tiles.Stroke(StrokeOperation::Lower, RADIUS, 1.0f);
	lower->Begin(Vec2(100.0f, 100.0f), 0.0);
	lower->Hold(1.0);
	EXPECT_GT(wrongErrors(), 0u);
	lower->End();
	EXPECT_EQ(wrongErrors(), 0u);
}
