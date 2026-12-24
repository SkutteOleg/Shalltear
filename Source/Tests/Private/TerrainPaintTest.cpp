#include "TestsPCH.h"

#include "TerrainEditFixtures.h"

#include "FarCache/FarCache.h"
#include "Shalltear/Core/Math/AnimationCurve.h"

#include <algorithm>
#include <iterator>
#include <span>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	using TerrainTools::StrokeOperation;

	constexpr f32 RADIUS = 8.0f;

	class PaintTiles : public FlatTiles {
	public:
		explicit PaintTiles(const char* name) : FlatTiles(name, 1, 1) {}

		std::unique_ptr<TerrainTools::TerrainStroke> Paint(u16 layer, f32 radius, f32 opacity) {
			TerrainTools::StrokeBrush brush;
			brush.shape.falloff = &_flat;
			brush.radius = radius;
			brush.opacity = opacity;
			TerrainTools::StrokeParams params;
			params.layer = layer;
			return std::make_unique<TerrainTools::TerrainStroke>(Hot(), Reader(), StrokeOperation::PaintLayer, brush, params);
		}

		void Dab(u16 layer, f32 radius, f32 opacity, Vec2 at) {
			auto stroke = Paint(layer, radius, opacity);
			stroke->Begin(at, 0.0);
			stroke->End();
		}

		u8 Weight(u16 layer, i32 x, i32 z) {
			TerrainTools::Grid<u8> grid;
			str error;
			if (!Reader().ReadPlane(TerrainTools::SampleRect{x, z, x, z}, layer, grid, error) || grid.values.empty()) {
				return 0;
			}
			return grid.values[0];
		}

		Vector<TerrainTools::TileLayerWeights>& Planes() { return Hot()->Find(0, 0)->data->weights; }

		void Remap(std::span<const i32> map) {
			Vector<TerrainTools::TileLayerWeights>& planes = Planes();
			TerrainTools::RemapTileLayers(planes, map, static_cast<size_t>(Hot()->GetSide()) * Hot()->GetSide());
		}

		u32 WrongSums() {
			const Vector<TerrainTools::TileLayerWeights>& planes = Planes();
			if (planes.empty()) {
				return 0;
			}
			u32 wrong = 0;
			for (size_t at = 0; at < planes[0].weights.size(); ++at) {
				u32 sum = 0;
				for (const TerrainTools::TileLayerWeights& plane : planes) {
					sum += plane.weights[at];
				}
				wrong += sum != 255 ? 1u : 0u;
			}
			return wrong;
		}
	private:
		AnimationCurve _flat{{Keyframe{.time = 0.0f, .value = 1.0f}, Keyframe{.time = 1.0f, .value = 1.0f}}, GetMemoryResource(MemTag::Scene)};
	};

	bool Listed(const TerrainImpl::PageData& page, u8 layer) {
		return std::find(std::begin(page.palette), std::end(page.palette), layer) != std::end(page.palette);
	}

} // anonymous namespace

TEST(TerrainPaintTest, PaintRaisesTheLayerToTheCeiling) {
	PaintTiles tiles("paint_ceiling");
	tiles.Dab(1, RADIUS, 0.5f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(tiles.Weight(1, 128, 128), 128);
	EXPECT_EQ(tiles.Weight(0, 128, 128), 127);
	EXPECT_EQ(tiles.Weight(1, 40, 40), 0);
	EXPECT_EQ(tiles.Weight(0, 40, 40), 255);
	tiles.Dab(1, RADIUS, 1.0f, Vec2(60.0f, 60.0f));
	EXPECT_EQ(tiles.Weight(1, 60, 60), 255);
	EXPECT_EQ(tiles.Weight(0, 60, 60), 0);
	EXPECT_EQ(tiles.WrongSums(), 0u);
}

TEST(TerrainPaintTest, HoldingStillAddsNothing) {
	PaintTiles tiles("paint_hold");
	auto stroke = tiles.Paint(1, RADIUS, 0.5f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	const u8 first = tiles.Weight(1, 128, 128);
	stroke->Hold(1.001);
	EXPECT_GE(stroke->GetDabCount(), 30u);
	EXPECT_EQ(tiles.Weight(1, 128, 128), first);
	stroke->MoveTo(Vec2(130.0f, 128.0f), 1.1);
	stroke->End();
	EXPECT_EQ(first, 128);
	EXPECT_EQ(tiles.Weight(1, 128, 128), 128);
	EXPECT_EQ(tiles.Weight(1, 137, 128), 128);
}

TEST(TerrainPaintTest, SecondStrokeAdds) {
	PaintTiles tiles("paint_second");
	tiles.Dab(1, RADIUS, 0.5f, Vec2(128.0f, 128.0f));
	ASSERT_EQ(tiles.Weight(1, 128, 128), 128);
	tiles.Dab(1, RADIUS, 0.5f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(tiles.Weight(1, 128, 128), 192);
	EXPECT_EQ(tiles.Weight(0, 128, 128), 63);
	EXPECT_EQ(tiles.WrongSums(), 0u);
}

TEST(TerrainPaintTest, OtherLayersScaleDown) {
	PaintTiles tiles("paint_scale");
	tiles.Dab(1, RADIUS, 0.5f, Vec2(128.0f, 128.0f));
	tiles.Dab(2, RADIUS, 0.5f, Vec2(128.0f, 128.0f));
	EXPECT_EQ(tiles.Weight(2, 128, 128), 128);
	EXPECT_EQ(tiles.Weight(1, 128, 128), 64);
	EXPECT_EQ(tiles.Weight(0, 128, 128), 63);
	EXPECT_EQ(tiles.Planes().size(), 3u);
	EXPECT_EQ(tiles.WrongSums(), 0u);
}

TEST(TerrainPaintTest, FirstLayerFillsTheTerrain) {
	PaintTiles tiles("paint_first");
	const TerrainTools::SampleRect whole{0, 0, 256, 256};
	Vector<u16> planes{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(tiles.Reader().ListPlanes(whole, planes, error)) << error;
	ASSERT_EQ(planes.size(), 1u);
	EXPECT_EQ(planes[0], 0);
	TerrainTools::Grid<u8> first;
	ASSERT_TRUE(tiles.Reader().ReadPlane(whole, 0, first, error)) << error;
	EXPECT_TRUE(std::all_of(first.values.begin(), first.values.end(), [](u8 value) { return value == 255; }));
	TerrainImpl::PageData page;
	TerrainTools::PageTexels texels;
	ASSERT_TRUE(TerrainTools::DeriveTilePage(tiles.Reader(), TerrainImpl::PageKey{0, 0, 0}, page, texels, error)) << error;
	EXPECT_EQ(page.palette[0], 0);
	EXPECT_EQ(page.palette[1], TerrainImpl::NO_LAYER);
	ASSERT_FALSE(page.surface.empty());
	EXPECT_TRUE(std::all_of(page.surface.begin(), page.surface.end(), [](u8 value) { return value == 0; }));
}

TEST(TerrainPaintTest, NinthLayerDropsTheWeakest) {
	PaintTiles tiles("paint_ninth");
	for (u16 layer = 1; layer <= 7; ++layer) {
		auto stroke = tiles.Paint(layer, layer == 3 ? 2.0f : 10.0f, 1.0f);
		stroke->Begin(Vec2(20.0f + 28.0f * static_cast<f32>(layer), 128.0f), 0.0);
		stroke->End();
		EXPECT_TRUE(stroke->TakeCrowdedPages().empty()) << layer;
	}
	auto ninth = tiles.Paint(8, 10.0f, 1.0f);
	ninth->Begin(Vec2(128.0f, 40.0f), 0.0);
	ninth->Hold(0.2);
	ninth->End();
	const Vector<TerrainImpl::PageKey> crowded = ninth->TakeCrowdedPages();
	ASSERT_EQ(crowded.size(), 1u);
	EXPECT_EQ(crowded[0], (TerrainImpl::PageKey{0, 0, 0}));
	EXPECT_TRUE(ninth->TakeCrowdedPages().empty());
	EXPECT_EQ(tiles.Weight(8, 128, 40), 255);

	TerrainImpl::PageData page;
	TerrainTools::PageTexels texels;
	str error;
	ASSERT_TRUE(TerrainTools::DeriveTilePage(tiles.Reader(), TerrainImpl::PageKey{0, 0, 0}, page, texels, error)) << error;
	EXPECT_EQ(std::count(std::begin(page.palette), std::end(page.palette), TerrainImpl::NO_LAYER), 0);
	EXPECT_TRUE(Listed(page, 0));
	EXPECT_TRUE(Listed(page, 8));
	EXPECT_FALSE(Listed(page, 3));
}

TEST(TerrainPaintTest, LayerAtAgreesWithTheSurface) {
	PaintTiles tiles("paint_layer_at");
	tiles.Dab(1, 0.5f, 1.0f, Vec2(100.0f, 100.0f));
	tiles.Dab(2, RADIUS, 0.5f, Vec2(160.0f, 160.0f));
	ASSERT_EQ(tiles.Weight(1, 100, 100), 255);
	ASSERT_EQ(tiles.Weight(1, 101, 100), 0);
	TerrainImpl::PageData page;
	TerrainTools::PageTexels texels;
	str error;
	ASSERT_TRUE(TerrainTools::DeriveTilePage(tiles.Reader(), TerrainImpl::PageKey{0, 0, 0}, page, texels, error)) << error;
	ASSERT_EQ(page.surface.size(), static_cast<size_t>(TerrainImpl::PAGE_CELLS) * TerrainImpl::PAGE_CELLS);
	for (const Vec2 point : {Vec2(100.2f, 100.2f), Vec2(99.8f, 99.8f), Vec2(160.5f, 160.5f), Vec2(40.5f, 40.5f)}) {
		u16 layer = 999;
		ASSERT_TRUE(TerrainTools::LayerAt(tiles.Reader(), point, layer));
		const size_t cell = static_cast<size_t>(point.y) * TerrainImpl::PAGE_CELLS + static_cast<size_t>(point.x);
		EXPECT_EQ(layer, page.surface[cell]) << point.x << ", " << point.y;
	}
}

TEST(TerrainPaintTest, LastWeightDropsThePlane) {
	PaintTiles tiles("paint_last");
	tiles.Dab(1, 200.0f, 1.0f, Vec2(128.0f, 128.0f));
	ASSERT_EQ(tiles.Planes().size(), 1u);
	EXPECT_EQ(tiles.Planes()[0].layer, 1);
	EXPECT_EQ(tiles.Weight(1, 0, 0), 255);
	EXPECT_EQ(tiles.Weight(0, 256, 256), 0);
	tiles.Dab(0, 200.0f, 1.0f, Vec2(128.0f, 128.0f));
	EXPECT_TRUE(tiles.Planes().empty());
	EXPECT_EQ(tiles.Weight(0, 256, 256), 255);
}

TEST(TerrainPaintTest, RemoveLayerClearsItsWeights) {
	PaintTiles tiles("paint_remove");
	tiles.Dab(1, RADIUS, 0.5f, Vec2(64.0f, 64.0f));
	tiles.Dab(2, RADIUS, 1.0f, Vec2(192.0f, 192.0f));
	const i32 removeFirst[3] = {0, -1, 1};
	tiles.Remap(removeFirst);
	EXPECT_EQ(tiles.Weight(0, 64, 64), 255);
	EXPECT_EQ(tiles.Weight(1, 64, 64), 0);
	EXPECT_EQ(tiles.Weight(1, 192, 192), 255);
	EXPECT_EQ(tiles.Weight(0, 192, 192), 0);
	ASSERT_EQ(tiles.Planes().size(), 2u);
	EXPECT_EQ(tiles.Planes()[1].layer, 1);
	EXPECT_EQ(tiles.WrongSums(), 0u);

	const i32 removeBase[2] = {-1, 0};
	tiles.Remap(removeBase);
	EXPECT_TRUE(tiles.Planes().empty());
	EXPECT_EQ(tiles.Weight(0, 64, 64), 255);
}

TEST(TerrainPaintTest, ReorderMovesTheWeights) {
	PaintTiles tiles("paint_reorder");
	tiles.Dab(1, RADIUS, 0.5f, Vec2(64.0f, 64.0f));
	tiles.Dab(2, RADIUS, 1.0f, Vec2(192.0f, 192.0f));
	const i32 swap[3] = {0, 2, 1};
	tiles.Remap(swap);
	EXPECT_EQ(tiles.Weight(2, 64, 64), 128);
	EXPECT_EQ(tiles.Weight(0, 64, 64), 127);
	EXPECT_EQ(tiles.Weight(1, 192, 192), 255);
	EXPECT_EQ(tiles.Weight(1, 64, 64), 0);
	EXPECT_TRUE(std::is_sorted(tiles.Planes().begin(), tiles.Planes().end(),
							   [](const TerrainTools::TileLayerWeights& a, const TerrainTools::TileLayerWeights& b) { return a.layer < b.layer; }));
	EXPECT_EQ(tiles.WrongSums(), 0u);

	Vector<TerrainTools::TileLayerWeights> none{GetMemoryResource(MemTag::Editor)};
	const i32 moveBase[2] = {1, 0};
	TerrainTools::RemapTileLayers(none, moveBase, 16);
	ASSERT_EQ(none.size(), 1u);
	EXPECT_EQ(none[0].layer, 1);
	EXPECT_TRUE(std::all_of(none[0].weights.begin(), none[0].weights.end(), [](u8 value) { return value == 255; }));
	EXPECT_EQ(none[0].weights.size(), 16u);
}

TEST(TerrainPaintTest, FullLayerLeavesNoStep) {
	PaintTiles tiles("paint_full");
	auto stroke = tiles.Paint(0, RADIUS, 1.0f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->End();
	EXPECT_TRUE(tiles.Planes().empty());
	EXPECT_TRUE(stroke->GetUndo().IsEmpty());
}

TEST(TerrainPaintTest, UndoKeepsTheEarlierLayer) {
	PaintTiles tiles("paint_undo_earlier");
	auto first = tiles.Paint(1, 40.0f, 0.5f);
	first->Begin(Vec2(140.0f, 128.0f), 0.0);
	first->MoveTo(Vec2(180.0f, 128.0f), 0.3);
	first->End();
	const u8 red = tiles.Weight(1, 160, 128);
	ASSERT_GT(red, 100);
	auto second = tiles.Paint(2, 40.0f, 0.5f);
	second->Begin(Vec2(120.0f, 128.0f), 0.0);
	second->MoveTo(Vec2(150.0f, 128.0f), 0.3);
	second->End();
	ASSERT_GT(tiles.Weight(2, 140, 128), 100);
	ASSERT_LT(tiles.Weight(1, 140, 128), red);
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), second->GetUndo(), error)) << error;
	EXPECT_EQ(tiles.Weight(1, 160, 128), red);
	EXPECT_EQ(tiles.Weight(2, 140, 128), 0);
	ASSERT_EQ(tiles.Planes().size(), 2u);
	EXPECT_EQ(tiles.WrongSums(), 0u);
}

TEST(TerrainPaintTest, PaintUndoes) {
	PaintTiles tiles("paint_undo");
	auto stroke = tiles.Paint(1, RADIUS, 0.5f);
	stroke->Begin(Vec2(128.0f, 128.0f), 0.0);
	stroke->MoveTo(Vec2(160.0f, 140.0f), 0.3);
	stroke->End();
	ASSERT_EQ(tiles.Planes().size(), 2u);
	const Vector<TerrainTools::TileLayerWeights> painted = tiles.Planes();
	str error;
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), stroke->GetUndo(), error)) << error;
	EXPECT_TRUE(tiles.Planes().empty());
	EXPECT_EQ(tiles.Weight(0, 128, 128), 255);
	ASSERT_TRUE(TerrainTools::SwapStrokeBlocks(*tiles.Hot(), stroke->GetUndo(), error)) << error;
	ASSERT_EQ(tiles.Planes().size(), painted.size());
	for (size_t at = 0; at < painted.size(); ++at) {
		EXPECT_EQ(tiles.Planes()[at].layer, painted[at].layer);
		EXPECT_TRUE(tiles.Planes()[at].weights == painted[at].weights) << at;
	}
}
