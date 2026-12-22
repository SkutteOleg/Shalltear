#include "TestsPCH.h"

#include "Graphics/GraphicsSettings.h"
#include "Graphics/ShadowReuse.h"

#include "ShadingHarness.h"
#include "TestImages.h"

#include "Shalltear/Core/Graphics/InstancedMeshRenderer.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/ObjectShadow.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderGlobals.h"
#include "Shalltear/Core/Graphics/SkinnedMeshRenderer.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"

#include <algorithm>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace Shalltear;
using GraphicsInternal::CascadeStep;
using GraphicsInternal::CasterChange;
using GraphicsInternal::CasterList;
using GraphicsInternal::CasterTracker;
using GraphicsInternal::KeptCascade;
using GraphicsInternal::ShadowAtlasAllocator;
using GraphicsInternal::ShadowTile;
using GraphicsInternal::ShadowTileRequest;
using GraphicsInternal::ShadowTiles;
using GraphicsInternal::SunChanges;
using GraphicsInternal::TrackedCaster;
using ShadingTest::MaterialReadbackFixture;

namespace {

	AABB BoxAt(f32 x) {
		return AABB(Vec3(x - 0.5f, -0.5f, -0.5f), Vec3(x + 0.5f, 0.5f, 0.5f));
	}

	TrackedCaster CasterAt(u64 id, f32 x, u64 key = 1) {
		TrackedCaster caster;
		caster.id = id;
		caster.key = key;
		caster.bounds = BoxAt(x);
		return caster;
	}

	std::vector<f32> Track(CasterTracker& tracker, const std::vector<TrackedCaster>& casters) {
		tracker.Begin(CasterList::Meshes, static_cast<u32>(casters.size()));
		for (u32 slot = 0; slot < casters.size(); ++slot) {
			tracker.Slot(CasterList::Meshes, slot) = casters[slot];
		}
		tracker.End();
		std::vector<f32> changed;
		for (const CasterChange& change : tracker.Changes()) {
			changed.push_back(change.bounds.Center().x);
		}
		std::sort(changed.begin(), changed.end());
		return changed;
	}

	constexpr u64 OWNER = 7;
	constexpr u32 ATLAS = 1024;

	struct Request {
		u64 light = 0;
		u32 size = 256;
		u32 faces = 1;
	};

	std::vector<ShadowTileRequest> ListTiles(const std::vector<Request>& lights) {
		std::vector<ShadowTileRequest> tiles;
		for (const Request& light : lights) {
			for (u32 face = 0; face < light.faces; ++face) {
				tiles.push_back({light.light, face, light.size, {}});
			}
		}
		return tiles;
	}

	void Finish(ShadowTiles& tiles, u64 owner, const std::vector<ShadowTileRequest>& requests) {
		for (const ShadowTileRequest& request : requests) {
			ShadowTile* tile = tiles.Find(owner, request.light, request.face);
			tile->key = 1;
			tile->current = true;
			tile->uses = 4;
			tile->repair = {};
		}
	}

	bool Overlaps(const ShadowTiles& tiles) {
		const std::span<const ShadowTile> all = tiles.Tiles();
		for (size_t a = 0; a < all.size(); ++a) {
			for (size_t b = a + 1; b < all.size(); ++b) {
				if (all[a].rect.Intersects(all[b].rect)) {
					return true;
				}
			}
		}
		return false;
	}

} // anonymous namespace

TEST(CasterTrackerTest, ComparesFromSecondFrame) {
	CasterTracker tracker;
	EXPECT_FALSE(tracker.Compares());
	EXPECT_TRUE(Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 10.0f)}).empty());
	EXPECT_FALSE(tracker.Compares());
	EXPECT_TRUE(Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 10.0f)}).empty());
	EXPECT_TRUE(tracker.Compares());
}

TEST(CasterTrackerTest, MovedCasterReportsOldAndNewBounds) {
	CasterTracker tracker;
	Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 10.0f)});
	EXPECT_EQ(Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 30.0f, 5)}), (std::vector<f32>{10.0f, 30.0f}));
	EXPECT_TRUE(Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 30.0f, 5)}).empty());
}

TEST(CasterTrackerTest, RemovalReportsOnlyRemovedCaster) {
	const std::vector<TrackedCaster> all{CasterAt(1, 0.0f), CasterAt(2, 10.0f), CasterAt(3, 20.0f), CasterAt(4, 30.0f)};
	for (const std::vector<TrackedCaster>& after : {std::vector<TrackedCaster>{all[0], all[3], all[2]}, std::vector<TrackedCaster>{all[0], all[2], all[3]}}) {
		CasterTracker tracker;
		Track(tracker, all);
		EXPECT_EQ(Track(tracker, after), (std::vector<f32>{10.0f}));
		EXPECT_EQ(Track(tracker, all), (std::vector<f32>{10.0f}));
	}
}

TEST(CasterTrackerTest, UntrackedRemovalReportsNothing) {
	CasterTracker tracker;
	Track(tracker, {CasterAt(1, 0.0f), TrackedCaster{}, CasterAt(3, 20.0f)});
	EXPECT_TRUE(Track(tracker, {CasterAt(1, 0.0f), CasterAt(3, 20.0f)}).empty());
	EXPECT_TRUE(Track(tracker, {CasterAt(1, 0.0f), TrackedCaster{}, CasterAt(3, 20.0f)}).empty());
}

TEST(CasterTrackerTest, ShiftedCasterWithNewKeyIsReported) {
	CasterTracker tracker;
	Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 10.0f), CasterAt(3, 20.0f)});
	EXPECT_EQ(Track(tracker, {CasterAt(3, 40.0f, 9), CasterAt(2, 10.0f)}), (std::vector<f32>{0.0f, 20.0f, 40.0f}));
}

TEST(CasterTrackerTest, CasterDrawingNothingHasNoBounds) {
	CasterTracker tracker;
	Track(tracker, {CasterAt(1, 0.0f), CasterAt(2, 10.0f, 0)});
	EXPECT_EQ(Track(tracker, {CasterAt(1, 0.0f, 0), CasterAt(2, 10.0f)}), (std::vector<f32>{0.0f, 10.0f}));
	EXPECT_EQ(Track(tracker, {TrackedCaster{}, CasterAt(2, 10.0f)}), std::vector<f32>{});
}

TEST(CasterTrackerTest, ObjectMapMembersSkipCascades) {
	CasterTracker tracker;
	TrackedCaster caster = CasterAt(1, 0.0f);
	Track(tracker, {caster});
	caster.key = 2;
	caster.maps = GraphicsInternal::LAMP_MAPS;
	Track(tracker, {caster});
	ASSERT_EQ(tracker.Changes().size(), 2u);
	EXPECT_EQ(tracker.Changes()[0].maps, GraphicsInternal::ALL_MAPS);
	EXPECT_EQ(tracker.Changes()[1].maps, GraphicsInternal::LAMP_MAPS);
}

TEST(ShadowTilesTest, TilesStayInPlace) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> first = ListTiles({{1, 256, 1}, {2, 128, 6}, {3, 256, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, first));
	Finish(tiles, OWNER, first);
	const RectI last = tiles.Find(OWNER, 3, 0)->rect;

	std::vector<ShadowTileRequest> second = ListTiles({{3, 256, 1}, {4, 128, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 2, second));
	EXPECT_EQ(tiles.Find(OWNER, 3, 0)->rect, last);
	EXPECT_TRUE(tiles.Find(OWNER, 3, 0)->current);
	EXPECT_FALSE(tiles.Find(OWNER, 4, 0)->current);
	ASSERT_NE(tiles.Find(OWNER, 1, 0), nullptr);
	EXPECT_TRUE(tiles.Find(OWNER, 1, 0)->current);
	EXPECT_FALSE(Overlaps(tiles));

	tiles.Find(OWNER, 1, 0)->current = false;
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 3, second));
	EXPECT_EQ(tiles.Find(OWNER, 1, 0), nullptr);
	EXPECT_EQ(tiles.Find(OWNER, 3, 0)->rect, last);
	EXPECT_TRUE(tiles.Find(OWNER, 3, 0)->current);
}

TEST(ShadowTilesTest, NewSizeDrawsTileAgain) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> requests = ListTiles({{1, 256, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, requests));
	Finish(tiles, OWNER, requests);
	requests = ListTiles({{1, 512, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 2, requests));
	EXPECT_FALSE(tiles.Find(OWNER, 1, 0)->current);
	EXPECT_EQ(tiles.Find(OWNER, 1, 0)->key, 0u);
	EXPECT_EQ(tiles.Find(OWNER, 1, 0)->rect.size.x, 512);
	EXPECT_EQ(tiles.Tiles().size(), 1u);
}

TEST(ShadowTilesTest, FullAtlasDropsIdleTilesFirst) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	for (u64 frame = 1; frame <= 5; ++frame) {
		std::vector<ShadowTileRequest> one = ListTiles({{frame <= 4 ? frame : 1, 512, 1}});
		ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, frame, one));
		Finish(tiles, OWNER, one);
	}
	ASSERT_EQ(tiles.Tiles().size(), 4u);
	std::vector<ShadowTileRequest> next = ListTiles({{5, 512, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 6, next));
	EXPECT_NE(tiles.Find(OWNER, 1, 0), nullptr);
	EXPECT_NE(tiles.Find(OWNER, 5, 0), nullptr);
	EXPECT_EQ(tiles.Tiles().size(), 4u);
	EXPECT_FALSE(Overlaps(tiles));
}

TEST(ShadowTilesTest, IdleTileLeavesInTime) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> idle = ListTiles({{1, 256, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, idle));
	Finish(tiles, OWNER, idle);
	std::vector<ShadowTileRequest> used = ListTiles({{2, 256, 1}});
	for (u64 frame = 2; frame <= 60; ++frame) {
		ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, frame, used));
		Finish(tiles, OWNER, used);
	}
	EXPECT_NE(tiles.Find(OWNER, 1, 0), nullptr);
	for (u64 frame = 61; frame <= 200; ++frame) {
		ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, frame, {}));
	}
	EXPECT_EQ(tiles.Tiles().size(), 0u);
}

TEST(ShadowTilesTest, OtherViewTilesStayWithRoom) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> requests = ListTiles({{1, 256, 6}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, requests));
	Finish(tiles, OWNER, requests);
	std::vector<ShadowTileRequest> other = ListTiles({{1, 256, 6}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER + 1, 1, other));
	ASSERT_EQ(tiles.Tiles().size(), 12u);
	EXPECT_FALSE(Overlaps(tiles));
	for (u32 face = 0; face < 6; ++face) {
		EXPECT_TRUE(tiles.Find(OWNER, 1, face)->current);
		EXPECT_FALSE(tiles.Find(OWNER + 1, 1, face)->current);
	}
}

TEST(ShadowTilesTest, FragmentedAtlasIsPackedAgain) {
	std::mt19937 random(20261222);
	for (u32 round = 0; round < 200; ++round) {
		ShadowTiles tiles;
		ShadowAtlasAllocator allocator;
		for (u64 frame = 1; frame <= 12; ++frame) {
			std::vector<Request> lights;
			u32 area = 0;
			for (u64 light = 1; light <= 24; ++light) {
				const u32 size = 64u << (random() % 4);
				const u32 faces = random() % 3 == 0 ? 6u : 1u;
				if (random() % 2 == 0 && area + size * size * faces <= ATLAS * ATLAS) {
					area += size * size * faces;
					lights.push_back({light, size, faces});
				}
			}
			std::vector<ShadowTileRequest> requests = ListTiles(lights);
			ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, frame, requests)) << "round " << round << ", frame " << frame;
			for (const ShadowTileRequest& request : requests) {
				const ShadowTile* tile = tiles.Find(OWNER, request.light, request.face);
				ASSERT_NE(tile, nullptr);
				EXPECT_EQ(tile->rect, request.rect);
				EXPECT_EQ(tile->rect.size.x, static_cast<i32>(request.size));
			}
			ASSERT_FALSE(Overlaps(tiles)) << "round " << round << ", frame " << frame;
			Finish(tiles, OWNER, requests);
		}
	}
}

TEST(ShadowTilesTest, ChangeTouchesOnlyReachedMaps) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> requests = ListTiles({{1, 128, 6}, {2, 128, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, requests));
	Finish(tiles, OWNER, requests);
	for (u32 face = 0; face < 6; ++face) {
		ShadowTile& tile = *tiles.Find(OWNER, 1, face);
		tile.reach = Sphere(Vec3::Zero(), 10.0f);
		tile.viewProjection = GraphicsInternal::BuildPointFaceView(Vec3::Zero(), face, 10.0f, 128, 3, 0.1f).viewProjection;
	}
	ShadowTile& spot = *tiles.Find(OWNER, 2, 0);
	spot.reach = Sphere(Vec3(0.0f, 0.0f, 40.0f), 10.0f);
	spot.viewProjection =
		GraphicsInternal::BuildSpotView(Vec3(0.0f, 0.0f, 40.0f), Vec3(1.0f, 0.0f, 0.0f), 45.0f, 10.0f, 128, 0.1f).viewProjection;

	const auto count = [&](bool ShadowTile::* state) {
		u32 faces = 0;
		for (u32 face = 0; face < 6; ++face) {
			const ShadowTile& tile = *tiles.Find(OWNER, 1, face);
			EXPECT_EQ(tile.touched, !tile.current);
			faces += tile.*state ? 1u : 0u;
		}
		return faces;
	};
	const CasterChange nearFace{BoxAt(5.0f)};
	tiles.Invalidate(OWNER, {&nearFace, 1});
	EXPECT_EQ(count(&ShadowTile::touched), 0u);
	u32 repaired = 0;
	for (u32 face = 0; face < 6; ++face) {
		repaired += tiles.Find(OWNER, 1, face)->repair.size.x > 0 ? 1u : 0u;
	}
	EXPECT_EQ(repaired, 1u);
	EXPECT_TRUE(tiles.Find(OWNER, 2, 0)->current);

	CasterChange loose = nearFace;
	loose.looseBounds = true;
	tiles.Invalidate(OWNER, {&loose, 1});
	EXPECT_EQ(count(&ShadowTile::touched), 1u);
	Finish(tiles, OWNER, requests);
	const CasterChange large{AABB(Vec3(3.0f, -3.0f, -3.0f), Vec3(5.0f, 3.0f, 3.0f))};
	tiles.Invalidate(OWNER, {&large, 1});
	EXPECT_GE(count(&ShadowTile::touched), 1u);
	Finish(tiles, OWNER, requests);
	const CasterChange aroundLamp{AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f))};
	tiles.Invalidate(OWNER, {&aroundLamp, 1});
	EXPECT_EQ(count(&ShadowTile::touched), 6u);
	Finish(tiles, OWNER, requests);
	const CasterChange pastLamp{AABB(Vec3(-5.0f, 0.1f, 0.1f), Vec3(5.0f, 0.2f, 0.2f))};
	tiles.Invalidate(OWNER, {&pastLamp, 1});
	EXPECT_EQ(count(&ShadowTile::touched), 4u);

	const CasterChange outOfRange{BoxAt(11.0f)};
	const CasterChange sunOnly{BoxAt(5.0f), static_cast<u8>(GraphicsInternal::ALL_MAPS & ~GraphicsInternal::LAMP_MAPS)};
	Finish(tiles, OWNER, requests);
	tiles.Invalidate(OWNER, {&sunOnly, 1});
	EXPECT_EQ(count(&ShadowTile::current), 6u);
	tiles.Invalidate(OWNER, {&outOfRange, 1});
	for (u32 face = 0; face < 6; ++face) {
		EXPECT_TRUE(tiles.Find(OWNER, 1, face)->current);
		EXPECT_FALSE(tiles.Find(OWNER, 1, face)->touched);
	}
	const CasterChange unbounded{AABB::Empty()};
	tiles.Invalidate(OWNER + 1, {&unbounded, 1});
	EXPECT_TRUE(tiles.Find(OWNER, 1, 0)->current);
	tiles.Invalidate(OWNER, {&unbounded, 1});
	EXPECT_FALSE(tiles.AnyCurrent());
}

TEST(ShadowTilesTest, BusyMapRestsLonger) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> requests = ListTiles({{1, 256, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, requests));
	ShadowTile& tile = *tiles.Find(OWNER, 1, 0);
	tile.key = 1;
	tile.reach = Sphere(Vec3::Zero(), 10.0f);
	tile.viewProjection = GraphicsInternal::BuildSpotView(Vec3::Zero(), Vec3(1.0f, 0.0f, 0.0f), 90.0f, 10.0f, 256, 0.1f).viewProjection;
	const auto drawnWhole = [&](const AABB* changed) {
		const CasterChange change{changed ? *changed : AABB()};
		tiles.Invalidate(OWNER, {&change, changed ? 1u : 0u});
		if (tile.current) {
			tile.Used();
			return false;
		}
		tile.uses = 0;
		tile.current = !tile.touched;
		return tile.current;
	};
	const AABB small(Vec3(6.0f, 1.0f, 1.0f), Vec3(6.5f, 1.5f, 1.5f));
	const AABB large(Vec3(3.0f, -3.0f, -3.0f), Vec3(5.0f, 3.0f, 3.0f));
	EXPECT_TRUE(drawnWhole(&small));
	for (u32 frame = 0; frame < 6; ++frame) {
		EXPECT_FALSE(drawnWhole(&small));
		EXPECT_TRUE(tile.current);
	}
	u32 whole = 0;
	for (u32 frame = 0; frame < 400; ++frame) {
		whole += drawnWhole(frame % 2 == 0 ? &large : nullptr) ? 1u : 0u;
	}
	EXPECT_GT(whole, 3u);
	EXPECT_LT(whole, 12u);
	u32 frame = 0;
	while (!drawnWhole(nullptr)) {
		ASSERT_LT(++frame, 40u);
	}
}

TEST(ShadowTilesTest, RepairCoversChangeInItsMap) {
	ShadowTiles tiles;
	ShadowAtlasAllocator allocator;
	std::vector<ShadowTileRequest> requests = ListTiles({{1, 256, 1}});
	ASSERT_TRUE(tiles.Place(allocator, ATLAS, OWNER, 1, requests));
	Finish(tiles, OWNER, requests);
	ShadowTile& tile = *tiles.Find(OWNER, 1, 0);
	tile.reach = Sphere(Vec3::Zero(), 10.0f);
	tile.viewProjection = GraphicsInternal::BuildSpotView(Vec3::Zero(), Vec3(1.0f, 0.0f, 0.0f), 90.0f, 10.0f, 256, 0.1f).viewProjection;
	const CasterChange change{AABB(Vec3(6.0f, 1.0f, 1.0f), Vec3(6.5f, 1.5f, 1.5f))};
	tiles.Invalidate(OWNER, {&change, 1});
	ASSERT_TRUE(tile.current);
	const RectI first = tile.repair;
	EXPECT_GT(first.size.x, 0);
	EXPECT_LT(first.size.x, 48);
	EXPECT_LT(first.size.y, 48);
	const GraphicsInternal::CullVolume casters = GraphicsInternal::MapCasters(tile.viewProjection, first, 256);
	EXPECT_TRUE(casters.partial);
	for (u32 corner = 0; corner < 8; ++corner) {
		const Vec3 point((corner & 1u) != 0 ? 6.5f : 6.0f, (corner & 2u) != 0 ? 1.5f : 1.0f, (corner & 4u) != 0 ? 1.5f : 1.0f);
		const Vec4 clip = tile.viewProjection * Vec4(point, 1.0f);
		const Vec2I texel(static_cast<i32>(128.0f + 128.0f * clip.x / clip.w), static_cast<i32>(128.0f - 128.0f * clip.y / clip.w));
		EXPECT_TRUE(first.Contains(texel)) << corner;
		EXPECT_TRUE(casters.Intersects(AABB(point, point))) << corner;
	}
	EXPECT_TRUE(casters.Intersects(AABB(Vec3(3.0f, 0.5f, 0.5f), Vec3(3.2f, 0.75f, 0.75f))));
	EXPECT_FALSE(casters.Intersects(AABB(Vec3(6.0f, -1.5f, 1.0f), Vec3(6.5f, -1.0f, 1.5f))));
	EXPECT_FALSE(casters.Intersects(AABB(Vec3(6.0f, 1.0f, -1.5f), Vec3(6.5f, 1.5f, -1.0f))));

	const CasterChange other{AABB(Vec3(6.0f, 0.0f, 1.0f), Vec3(6.5f, 0.5f, 1.5f))};
	tiles.Invalidate(OWNER, {&other, 1});
	EXPECT_TRUE(tile.current);
	EXPECT_TRUE(tile.repair.Left() <= first.Left() && tile.repair.Top() <= first.Top() && tile.repair.Right() >= first.Right() &&
				tile.repair.Bottom() >= first.Bottom());
	EXPECT_GT(tile.repair.size.x * tile.repair.size.y, first.size.x * first.size.y);
}

namespace {

	GraphicsInternal::CascadeView SunMap(const Vec3& center, f32 radius) {
		GraphicsInternal::CascadeView map;
		map.view = Mat4::LookAt(center - Vec3(0.0f, 0.0f, 50.0f), center);
		map.projection = Mat4::OrthographicReverseZ(-radius, radius, -radius, radius, 0.0f, 50.0f + radius);
		map.viewProjection = map.projection * map.view;
		return map;
	}

	SunChanges NoChanges(const GraphicsInternal::CascadeView& map) { return {map.view.GetRow(0).XYZ(), map.view.GetRow(1).XYZ()}; }

} // anonymous namespace

TEST(SunChangesTest, NearChangesMerge) {
	const GraphicsInternal::CascadeView map = SunMap(Vec3::Zero(), 32.0f);
	SunChanges changes = NoChanges(map);
	changes.Add(BoxAt(0.0f));
	changes.Add(BoxAt(0.5f));
	EXPECT_EQ(changes.Count(), 1u);
	changes.Add(BoxAt(10.0f));
	EXPECT_EQ(changes.Count(), 2u);
	changes.Add(AABB(Vec3(0.0f, -0.5f, -30.0f), Vec3(10.0f, 0.5f, 30.0f)));
	EXPECT_EQ(changes.Count(), 1u);
	for (i32 i = 0; i < 40; ++i) {
		changes.Add(AABB(Vec3(-20.0f + static_cast<f32>(i), 5.0f + static_cast<f32>(i % 5) * 4.0f, 0.0f), Vec3(-19.5f + static_cast<f32>(i), 5.5f + static_cast<f32>(i % 5) * 4.0f, 0.5f)));
		ASSERT_LE(changes.Count(), SunChanges::MAX_RECTS);
	}
	EXPECT_EQ(changes.Count(), SunChanges::MAX_RECTS);
}

TEST(SunChangesTest, RectsCoverEachChange) {
	const GraphicsInternal::CascadeView map = SunMap(Vec3(3.0f, -2.0f, 1.0f), 16.0f);
	std::mt19937 random(20261222);
	SunChanges changes = NoChanges(map);
	std::vector<AABB> boxes;
	auto pick = [&](f32 range) { return (static_cast<f32>(random() % 2001) / 1000.0f - 1.0f) * range; };
	for (u32 i = 0; i < 30; ++i) {
		const Vec3 low(pick(14.0f), pick(14.0f), pick(14.0f));
		boxes.push_back(AABB(low, low + Vec3(0.25f, 0.5f, 0.75f)));
		changes.Add(boxes.back());
	}
	for (const AABB& box : boxes) {
		const Vec4 clip = map.viewProjection * Vec4(box.Center(), 1.0f);
		const Vec2I texel(static_cast<i32>(256.0f + 256.0f * clip.x), static_cast<i32>(256.0f - 256.0f * clip.y));
		bool drawn = !RectI(0, 0, 512, 512).Contains(texel);
		bool listed = false;
		for (u32 i = 0; i < changes.Count(); ++i) {
			drawn = drawn || changes.InMap(i, map, 512, 1).Contains(texel);
			listed = listed || changes.Casters(i, 0.0f).Intersects(AABB(box.Center(), box.Center()));
			EXPECT_TRUE(changes.Casters(i, 0.0f).partial);
		}
		EXPECT_TRUE(drawn);
		EXPECT_TRUE(listed);
	}
}

TEST(SunChangesTest, LargeChangesCoverMap) {
	const GraphicsInternal::CascadeView map = SunMap(Vec3::Zero(), 16.0f);
	SunChanges changes = NoChanges(map);
	changes.Add(BoxAt(0.0f));
	EXPECT_FALSE(changes.Covers(map, 512, 1, 0.25f));
	changes.Add(AABB(Vec3(-10.0f, -10.0f, 0.0f), Vec3(10.0f, 10.0f, 1.0f)));
	EXPECT_TRUE(changes.Covers(map, 512, 1, 0.25f));
	EXPECT_FALSE(changes.Covers(SunMap(Vec3::Zero(), 64.0f), 512, 1, 0.25f));
	EXPECT_FALSE(changes.Covers(SunMap(Vec3(100.0f, 0.0f, 0.0f), 16.0f), 512, 1, 0.25f));
	SunChanges unbounded = NoChanges(map);
	unbounded.Add(AABB::Empty());
	EXPECT_EQ(unbounded.Count(), 0u);
	EXPECT_TRUE(unbounded.Covers(map, 512, 1, 0.25f));
}

namespace {

	KeptCascade::Wanted Moved(f32 room, bool mayDrawWhole = true, f32 newRoom = 40.0f) {
		static u64 cut = 1;
		KeptCascade::Wanted wanted;
		wanted.settings = 7;
		wanted.cut = cut += 2;
		wanted.room = room;
		wanted.newRoom = newRoom;
		wanted.mayDrawWhole = mayDrawWhole;
		return wanted;
	}

	CascadeStep Play(KeptCascade& map, const KeptCascade::Wanted& wanted, bool calm = true) {
		const CascadeStep step = map.Next(wanted);
		const bool follows = map.rest == 0;
		if (follows && map.current) {
			map.Compared(calm);
		}
		if (step != CascadeStep::Keep) {
			map.Drawn({}, {}, wanted, step);
			map.current = follows;
		}
		return step;
	}

} // anonymous namespace

TEST(KeptCascadeTest, CalmMapIsDrawnWholeOnce) {
	KeptCascade map;
	EXPECT_EQ(Play(map, Moved(36.0f)), CascadeStep::Cut);
	EXPECT_EQ(Play(map, Moved(36.0f)), CascadeStep::Cut);
	EXPECT_EQ(Play(map, Moved(36.0f, false)), CascadeStep::Cut);
	EXPECT_EQ(Play(map, Moved(36.0f)), CascadeStep::Whole);
	for (u32 frame = 0; frame < 20; ++frame) {
		EXPECT_EQ(Play(map, Moved(36.0f - static_cast<f32>(frame))), CascadeStep::Keep);
	}
	EXPECT_EQ(Play(map, Moved(5.0f, false)), CascadeStep::Keep);
	EXPECT_EQ(Play(map, Moved(5.0f)), CascadeStep::Whole);
	EXPECT_EQ(Play(map, Moved(5.0f)), CascadeStep::Keep);
	KeptCascade::Wanted other = Moved(36.0f);
	other.settings = 8;
	EXPECT_NE(Play(map, other), CascadeStep::Keep);
}

TEST(KeptCascadeTest, MapWithNoRoomIsCut) {
	for (const KeptCascade::Wanted& tight : {Moved(-2.0f, true, -1.0f), Moved(1.0f, true, 2.0f)}) {
		KeptCascade map;
		KeptCascade::Wanted wanted = tight;
		u32 followed = 0;
		for (u32 frame = 0; frame < 400; ++frame) {
			wanted.cut += 2;
			EXPECT_EQ(Play(map, wanted), CascadeStep::Cut);
			followed += map.current ? 1u : 0u;
		}
		EXPECT_LT(followed, 40u);
		u32 frame = 0;
		while (Play(map, Moved(1.75f, true, 2.0f)) != CascadeStep::Whole) {
			ASSERT_LT(++frame, 40u);
		}
		for (u32 use = 0; use < 6; ++use) {
			EXPECT_EQ(Play(map, Moved(1.0f, true, 2.0f)), CascadeStep::Keep);
		}
		EXPECT_EQ(map.wait, 0u);
		EXPECT_EQ(Play(map, Moved(-0.5f, true, 2.0f)), CascadeStep::Whole);
	}
}

TEST(KeptCascadeTest, StillViewKeepsItsCut) {
	KeptCascade map;
	const KeptCascade::Wanted still = Moved(-5.0f, true, -5.0f);
	EXPECT_EQ(Play(map, still), CascadeStep::Cut);
	for (u32 frame = 0; frame < 5; ++frame) {
		EXPECT_EQ(Play(map, still), CascadeStep::Keep);
	}
	EXPECT_EQ(Play(map, Moved(36.0f)), CascadeStep::Whole);

	KeptCascade roomy;
	const KeptCascade::Wanted room = Moved(36.0f, true, 36.0f);
	EXPECT_EQ(Play(roomy, room), CascadeStep::Cut);
	u32 whole = 0;
	for (u32 frame = 0; frame < 20; ++frame) {
		whole += Play(roomy, room) == CascadeStep::Whole ? 1u : 0u;
	}
	EXPECT_EQ(whole, 1u);
	EXPECT_EQ(roomy.cut, 0u);
}

TEST(KeptCascadeTest, BusyMapRestsLonger) {
	KeptCascade map;
	u32 followed = 0;
	for (u32 frame = 0; frame < 400; ++frame) {
		EXPECT_EQ(Play(map, Moved(36.0f), false), CascadeStep::Cut);
		followed += map.current ? 1u : 0u;
	}
	EXPECT_LT(followed, 40u);
	u32 frame = 0;
	while (Play(map, Moved(36.0f)) != CascadeStep::Whole) {
		ASSERT_LT(++frame, 40u);
	}
}

TEST(KeptCascadeTest, ShortLivedMapsRest) {
	KeptCascade map;
	u32 whole = 0;
	bool last = false;
	for (u32 frame = 0; frame < 400; ++frame) {
		last = Play(map, Moved(last ? -1.0f : 36.0f)) == CascadeStep::Whole;
		whole += last ? 1u : 0u;
	}
	EXPECT_LT(whole, 20u);
	EXPECT_GT(whole, 4u);
}

TEST(KeptCascadeTest, RareChangeKeepsMapCalm) {
	KeptCascade map;
	Play(map, Moved(36.0f));
	Play(map, Moved(36.0f));
	ASSERT_EQ(Play(map, Moved(36.0f)), CascadeStep::Whole);
	for (u32 frame = 0; frame < 6; ++frame) {
		Play(map, Moved(36.0f));
	}
	EXPECT_EQ(Play(map, Moved(36.0f), false), CascadeStep::Keep);
	EXPECT_TRUE(map.calm);
	EXPECT_EQ(map.rest, 0u);
	map.Recut({}, Moved(36.0f));
	map.current = true;
	EXPECT_EQ(Play(map, Moved(36.0f)), CascadeStep::Whole);
}

TEST(SteadySunTest, SmallTurnsKeepDirection) {
	const Vec3 last = Vec3(0.3f, -1.0f, 0.2f).Normalized();
	const auto turned = [&](f32 angle) { return (last + Vec3(angle, 0.0f, 0.0f)).Normalized(); };
	EXPECT_EQ(GraphicsInternal::SteadySunDirection(last, turned(0.0001f), 1024), last);
	EXPECT_EQ(GraphicsInternal::SteadySunDirection(last, turned(0.001f), 1024), turned(0.001f));
	EXPECT_EQ(GraphicsInternal::SteadySunDirection(last, turned(0.001f), 128), last);
	EXPECT_EQ(GraphicsInternal::SteadySunDirection(Vec3::Zero(), last, 1024), last);
}

TEST(CasterTrackerTest, CrowdsAreRelativeToScene) {
	for (const u32 count : {200u, 4000u}) {
		CasterTracker tracker;
		std::vector<TrackedCaster> casters;
		for (u32 i = 0; i < count; ++i) {
			casters.push_back(CasterAt(i + 1, static_cast<f32>(i)));
		}
		Track(tracker, casters);
		for (u32 i = 0; i < 100; ++i) {
			casters[i].key = 2;
		}
		Track(tracker, casters);
		EXPECT_EQ(tracker.Changes().size(), 200u);
		EXPECT_EQ(tracker.Crowded(), count == 200u);
	}
}

namespace {

	constexpr const char* TIMED_SHADER = "#define SHALLTEAR_VERTEX_FUNCTION\n"
										 "#pragma shalltear_template lit\n"
										 "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
										 "[[vk::binding(SHALLTEAR_GLOBALS_BINDING, 0)]] cbuffer ShalltearGlobals { float4 casterOffset; };\n"
										 "void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n"
										 "\tvertex.positionOS = input.positionOS + casterOffset.xyz;\n"
										 "}\n"
										 "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {}\n";

	constexpr Vec2I ViewSize{192, 144};
	constexpr Vec3 DefaultEye{0.0f, 9.0f, -11.0f};
	constexpr u32 EDGE_PIXELS = 12;

	struct Shot {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		GraphicsStats stats;
	};

	u32 Differing(const Shot& a, const Shot& b, u32 tolerance = 0) {
		if (a.pixels.size() != b.pixels.size() || a.pixels.empty()) {
			return ~0u;
		}
		u32 count = 0;
		for (size_t at = 0; at + 3 < a.pixels.size(); at += 4) {
			u32 worst = 0;
			for (size_t channel = 0; channel < 3; ++channel) {
				const i32 delta = static_cast<i32>(a.pixels[at + channel]) - static_cast<i32>(b.pixels[at + channel]);
				worst = std::max(worst, static_cast<u32>(std::abs(delta)));
			}
			count += worst > tolerance ? 1u : 0u;
		}
		return count;
	}

	class DriftingCaster : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(DriftingCaster, ProceduralRenderer)
		SLT_END_REFLECT()

		Handle<MaterialAsset> material;
		ShadowCasting casting = ShadowCasting::TwoSided;
		Vec3 center{};
		f32 half = 0.75f;
		u64 revision = 0;

		u64 GetCasterRevision(const ProceduralLODView&, f32) override { return revision; }

		void Declare(ProceduralPlan& plan) override {
			plan.SetBounds(AABB(center - Vec3(0.75f, 0.0f, 0.75f), center + Vec3(0.75f, 0.0f, 0.75f)));
			plan.AddItem(material, center, casting);
		}

		void Record(ProceduralContext& context) override {
			MeshVertex corners[6];
			const Vec2 at[6] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
			for (u32 i = 0; i < 6; ++i) {
				corners[i].position = center + Vec3(at[i].x, 0.0f, at[i].y) * half;
				corners[i].normal = Vec3::Up();
				corners[i].tangent = Vec3(1.0f, 0.0f, 0.0f);
			}
			context.DrawTriangles(corners, true);
		}
	};

	SLT_REGISTER_TYPE(DriftingCaster)

	class ShadowReuseFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		Handle<MeshAsset> _cube;
		Handle<MeshAsset> _sphere;
		Handle<MeshAsset> _quad;
		Handle<MeshRenderer> _floor;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Guid _profileId;
		Vec3 _eye = DefaultEye;
		Vec3 _at{};
		Vec3 _up = Vec3::Up();
		f32 _fov = 55.0f;
		std::vector<MeshAsset*> _ownedMeshes;

		str ProjectSettingsDocument() const override { return "[Graphics]\n"; }

		void TearDown() override {
			GraphicsInternal::SetShadowMapReuse(true);
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			for (MeshAsset* mesh : _ownedMeshes) {
				mesh->NotifyUnloaded();
				Delete(mesh);
			}
			_ownedMeshes.clear();
			MaterialReadbackFixture::TearDown();
		}

		void UseProfile(const std::function<void(GraphicsProfile&)>& tune) {
			if (!_profileId.IsValid()) {
				_profileId = AssetDatabase::CreateAsset(Path("project://Reuse.slprofile"), StringHash("GraphicsProfile"));
				ASSERT_TRUE(_profileId.IsValid());
			}
			auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(_profileId));
			ASSERT_NE(profile, nullptr);
			profile->shadowDistance = 40.0f;
			profile->shadowAtlasSize = 1024;
			tune(*profile);
			GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			ASSERT_NE(settings, nullptr);
			settings->qualityProfiles = _profileId.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
		}

		void BuildRoom() {
			if (!RenderSystem::IsRenderingAvailable()) {
				GTEST_SKIP() << "no Vulkan device available";
			}
			UseProfile([](GraphicsProfile&) {});
			Asset* cube = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)));
			Asset* sphere = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Sphere)));
			Asset* quad = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Quad)));
			ASSERT_NE(cube, nullptr);
			ASSERT_NE(sphere, nullptr);
			ASSERT_NE(quad, nullptr);
			_cube = Handle<MeshAsset>(static_cast<MeshAsset*>(cube));
			_sphere = Handle<MeshAsset>(static_cast<MeshAsset*>(sphere));
			_quad = Handle<MeshAsset>(static_cast<MeshAsset*>(quad));
			_scene = SceneSystem::CreateScene("Room");
			_target = RenderSystem::CreateViewTarget(ViewSize);
			ASSERT_NE(_target, INVALID_VIEW_TARGET);
			_floor = AddProp(_cube, Vec3(0.0f, -0.25f, 0.0f), Vec3(24.0f, 0.5f, 24.0f));
		}

		Handle<MeshRenderer> AddSheet(const Vec3& position, bool facesUp) {
			const Handle<MeshRenderer> sheet = AddProp(_quad, position, Vec3(2.0f, 2.0f, 1.0f));
			TurnSheet(sheet, facesUp);
			return sheet;
		}

		static void TurnSheet(const Handle<MeshRenderer>& sheet, bool up) {
			sheet->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(0.0f, up ? 1.0f : -1.0f, 0.0f)));
		}

		Handle<MeshRenderer> AddProp(const Handle<MeshAsset>& mesh, const Vec3& position, const Vec3& scale = Vec3::One()) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Prop", _scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(mesh);
			return renderer;
		}

		Handle<Light> AddLamp(LightType type, const Vec3& position, const Vec3& direction = Vec3(0.0f, -1.0f, 0.0f)) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Lamp", _scene);
			object->SetLocalPosition(position);
			object->SetLocalRotation(Quat::LookRotation(direction.Normalized()));
			Handle<Light> light = object->AddComponent<Light>();
			light->SetLightType(type);
			light->SetIntensity(type == LightType::Directional ? 2.0f : 60.0f);
			light->SetRange(14.0f);
			light->SetSpotAngleDeg(90.0f);
			return light;
		}

		ViewDesc View() const {
			ViewDesc desc;
			desc.view = Mat4::LookAt(_eye, _at, _up);
			desc.projection = Mat4::PerspectiveReverseZ(_fov, static_cast<f32>(ViewSize.x) / static_cast<f32>(ViewSize.y), 0.1f, 100.0f);
			desc.cameraPosition = _eye;
			desc.clearColor = Color::Black();
			return desc;
		}

		Shot Draw() {
			SceneSystem::EndFrame();
			Shot shot;
			RenderSystem::SubmitView(_target, View());
			RenderSystem::RenderAll();
			shot.stats = RenderSystem::GetStats();
			EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_target, shot.pixels, shot.size));
			return shot;
		}

		Shot DrawEachMap() {
			GraphicsInternal::SetShadowMapReuse(false);
			Shot shot = Draw();
			GraphicsInternal::SetShadowMapReuse(true);
			EXPECT_EQ(shot.stats.shadowMapsReused, 0u);
			return shot;
		}

		Shot Settle() {
			Shot shot = Draw();
			for (u32 frame = 0; frame < 4 && shot.stats.shadowMapsRendered > 0; ++frame) {
				shot = Draw();
			}
			EXPECT_EQ(shot.stats.shadowMapsRendered, 0u);
			EXPECT_GT(shot.stats.shadowMapsReused, 0u);
			return shot;
		}

		static bool Compares(u32 frame, u32 stride) { return (frame + 1) % stride < 2; }

		std::vector<Shot> Play(bool reuse, u32 frames, const std::function<void(u32)>& step, u32 stride = 1) {
			RenderSystem::DestroyViewTarget(_target);
			_target = RenderSystem::CreateViewTarget(ViewSize);
			GraphicsInternal::SetShadowMapReuse(reuse);
			std::vector<Shot> shots(frames);
			for (u32 frame = 0; frame < frames; ++frame) {
				step(frame);
				if (Compares(frame, stride)) {
					shots[frame] = Draw();
				}
			}
			GraphicsInternal::SetShadowMapReuse(true);
			return shots;
		}

		struct Totals {
			u32 fresh = 0;
			u32 drawn = 0;
			u32 most = 0;
			u32 freshDraws = 0;
			u32 draws = 0;
			u32 mostDraws = 0;
			std::vector<u32> reused;
		};

		Totals ExpectSameFrames(u32 frames, const std::function<void(u32)>& step, u32 settled, u32 tolerance = 2, u32 stride = 1) {
			const std::vector<Shot> fresh = Play(false, frames, step, stride);
			const std::vector<Shot> kept = Play(true, frames, step);
			Totals totals;
			for (u32 frame = 0; frame < frames; ++frame) {
				const GraphicsStats& stats = kept[frame].stats;
				totals.mostDraws = std::max(totals.mostDraws, stats.drawCalls + stats.drawCallsSaved);
				totals.reused.push_back(stats.shadowMapsReused);
				if (frame >= settled) {
					totals.fresh += stats.shadowMapsRendered + stats.shadowMapsReused;
					totals.drawn += stats.shadowMapsRendered;
					totals.most = std::max(totals.most, stats.shadowMapsRendered);
					totals.freshDraws += fresh[frame].stats.drawCalls + fresh[frame].stats.drawCallsSaved;
					totals.draws += stats.drawCalls + stats.drawCallsSaved;
				}
				if (Compares(frame, stride)) {
					EXPECT_LE(Differing(fresh[frame], kept[frame], tolerance), EDGE_PIXELS) << "frame " << frame;
					EXPECT_EQ(fresh[frame].stats.shadowMapsRendered, stats.shadowMapsRendered + stats.shadowMapsReused) << "frame " << frame;
				}
			}
			return totals;
		}

		void WalkCamera(u32 frame) {
			const f32 t = static_cast<f32>(frame);
			_eye = Vec3(0.03f * t, 3.0f, 0.02f * t - 12.0f);
			_at = _eye + Vec3(0.1f * std::sin(0.03f * t), -0.25f, 1.0f);
		}

		void AddCrates(i32 side) {
			for (i32 z = -side; z <= side; ++z) {
				for (i32 x = -side; x <= side; ++x) {
					AddProp((x + z) % 2 == 0 ? _cube : _sphere, Vec3(static_cast<f32>(x) * 2.0f, 0.75f, static_cast<f32>(z) * 2.0f), Vec3(0.75f, 1.5f, 0.75f));
				}
			}
		}

		struct Change {
			const char* name;
			std::function<void()> apply;
			u32 visible = 30;
		};

		void ExpectShownAtOnce(const std::vector<Change>& changes) {
			for (const Change& change : changes) {
				SCOPED_TRACE(change.name);
				const Shot before = Settle();
				change.apply();
				Shot shots[4];
				for (Shot& shot : shots) {
					shot = Draw();
				}
				const Shot fresh = DrawEachMap();
				EXPECT_GE(Differing(before, fresh), change.visible);
				for (u32 frame = 0; frame < std::size(shots); ++frame) {
					EXPECT_EQ(Differing(shots[frame], fresh), 0u) << "frame " << frame << " after the change, " << shots[frame].stats.shadowMapsRendered
																  << " maps drawn, " << shots[frame].stats.shadowMapsReused << " reused";
				}
				EXPECT_GT(shots[0].stats.shadowMapsRendered, 0u);
				EXPECT_EQ(shots[3].stats.shadowMapsRendered, 0u);
			}
		}

		MeshAsset* MakeBoard(bool morphed) {
			MeshAsset* mesh = New<MeshAsset>(MemTag::Asset);
			const Vec3 corners[4] = {{-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 1.0f}};
			for (const Vec3& corner : corners) {
				MeshVertex vertex;
				vertex.position = corner;
				vertex.normal = Vec3::Up();
				vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
				mesh->vertices.push_back(vertex);
				mesh->bounds.Encapsulate(corner);
			}
			mesh->indices.assign({0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2});
			SubMesh whole;
			whole.indexCount = static_cast<u32>(mesh->indices.size());
			whole.bounds = mesh->bounds;
			mesh->submeshes.push_back(whole);
			if (morphed) {
				MeshBlendShape shape;
				shape.name = "Fold";
				MeshBlendShapeFrame frame;
				for (u32 vertex : {1u, 2u}) {
					frame.vertices.push_back(vertex);
					frame.positionDeltas.push_back(Vec3(-1.5f, 0.0f, 0.0f));
				}
				shape.frames.push_back(std::move(frame));
				mesh->blendShapes.push_back(std::move(shape));
			}
			mesh->NotifyLoaded();
			_ownedMeshes.push_back(mesh);
			return mesh;
		}
	};

} // anonymous namespace

TEST_F(ShadowReuseFixture, StillLampsDrawNoMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(3.0f, 1.0f, 0.0f));
	AddProp(_sphere, Vec3(-3.0f, 1.0f, 1.0f));
	AddLamp(LightType::Point, Vec3(0.0f, 4.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(4.0f, 6.0f, 1.0f));
	const Shot fresh = DrawEachMap();
	EXPECT_EQ(fresh.stats.shadowMapsRendered, 7u);
	const Shot settled = Settle();
	EXPECT_EQ(settled.stats.shadowMapsReused, 7u);
	EXPECT_EQ(Differing(settled, fresh), 0u);
	EXPECT_LT(settled.stats.drawCalls, fresh.stats.drawCalls);
}

TEST_F(ShadowReuseFixture, CameraMovesDrawNoLampMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	for (i32 i = -2; i <= 2; ++i) {
		AddProp(_cube, Vec3(static_cast<f32>(i) * 2.0f, 1.0f, 2.0f));
	}
	AddLamp(LightType::Point, Vec3(0.0f, 4.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(4.0f, 6.0f, 1.0f));
	const Shot first = Settle();
	Shot last;
	for (i32 step = 1; step <= 8; ++step) {
		SCOPED_TRACE(step);
		_eye = DefaultEye + Vec3(static_cast<f32>(step) * 0.5f, 0.0f, static_cast<f32>(step) * 0.25f);
		last = Draw();
		EXPECT_EQ(last.stats.shadowMapsRendered, 0u);
		EXPECT_EQ(last.stats.shadowMapsReused, 7u);
	}
	const Shot fresh = DrawEachMap();
	EXPECT_GT(Differing(first, last), 1000u);
	EXPECT_LE(Differing(last, fresh, 2), EDGE_PIXELS);
}

TEST_F(ShadowReuseFixture, TurnedCameraSeesWholeMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(1.0f, 1.0f, 5.0f));
	AddProp(_cube, Vec3(-1.0f, 1.0f, -5.0f));
	AddLamp(LightType::Spot, Vec3(0.0f, 5.0f, 0.0f))->SetSpotAngleDeg(140.0f);
	_eye = Vec3(0.0f, 5.0f, 0.0f);
	_at = Vec3(0.0f, 0.0f, 6.0f);
	const auto draws = [](const Shot& shot) { return shot.stats.drawCalls + shot.stats.drawCallsSaved; };
	const Shot culled = DrawEachMap();
	for (u32 frame = 0; frame < 4; ++frame) {
		_floor->GetOwner()->SetLocalPosition(Vec3(0.125f * static_cast<f32>(frame), -0.25f, 0.0f));
		EXPECT_EQ(draws(Draw()), draws(culled)) << frame;
	}
	EXPECT_EQ(draws(Draw()), draws(culled) + 1);
	Settle();
	_at = Vec3(0.0f, 0.0f, -6.0f);
	const Shot turned = Draw();
	EXPECT_EQ(turned.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(turned.stats.shadowMapsReused, 1u);
	EXPECT_EQ(Differing(turned, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, MoverDrawsOnlyReachedMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MeshRenderer> mover = AddProp(_cube, Vec3(6.0f, 3.5f, 0.0f), Vec3(5.0f, 5.0f, 5.0f));
	AddProp(_cube, Vec3(-4.0f, 1.0f, 0.0f));
	AddLamp(LightType::Point, Vec3(0.0f, 4.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(-4.0f, 6.0f, 0.0f));
	const Shot first = Settle();
	Shot last;
	for (i32 step = 1; step <= 5; ++step) {
		SCOPED_TRACE(step);
		mover->GetOwner()->SetLocalPosition(Vec3(6.0f, 3.5f, 0.125f * static_cast<f32>(step)));
		last = Draw();
		EXPECT_EQ(last.stats.shadowMapsRendered, 1u);
		EXPECT_EQ(last.stats.shadowMapsReused, 6u);
	}
	EXPECT_GT(Differing(first, last), 30u);
	EXPECT_EQ(Differing(last, DrawEachMap()), 0u);

	Settle();
	mover->GetOwner()->SetLocalPosition(Vec3(40.0f, 3.0f, 0.0f));
	EXPECT_EQ(Draw().stats.shadowMapsRendered, 1u);
	Settle();
	mover->GetOwner()->SetLocalPosition(Vec3(41.0f, 3.0f, 0.0f));
	const Shot away = Draw();
	EXPECT_EQ(away.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(away.stats.shadowMapsReused, 7u);
}

TEST_F(ShadowReuseFixture, CasterChangesShowAtOnce) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Handle<MeshRenderer> box = AddProp(_cube, Vec3(2.0f, 1.0f, 0.0f), Vec3(1.5f, 1.5f, 1.5f));
	Handle<MeshRenderer> extra;
	AddLamp(LightType::Point, Vec3(0.0f, 5.0f, 0.0f));
	const Handle<InstancedMeshRenderer> field = SceneSystem::CreateObject("Field", _scene)->AddComponent<InstancedMeshRenderer>();
	field->SetMesh(_cube);
	MeshInstance instance;
	instance.position = Vec3(-3.0f, 1.0f, 1.0f);
	field->AddInstance(instance);
	const Handle<MeshRenderer> level = AddProp(_cube, Vec3(0.0f, 1.0f, 3.0f));
	const Handle<LODGroup> group = SceneSystem::CreateObject("Group", _scene)->AddComponent<LODGroup>();
	group->AddLevel(0.0f).objects.push_back(level->GetOwner());
	Handle<MeshAsset> board(MakeBoard(false));
	const Handle<MeshRenderer> sheet = AddProp(board, Vec3(-1.0f, 2.0f, -2.0f));
	const Handle<MeshRenderer> awning = AddSheet(Vec3(4.0f, 2.0f, -2.0f), true);
	InstanceBatch hedge;
	hedge.SetOwner(SceneSystem::CreateObject("Hedge", _scene));
	hedge.SetMesh(_cube);
	const MeshInstance bush{Vec3(1.0f, 1.0f, -4.0f), Quat::Identity(), Vec3(2.0f, 1.0f, 0.5f), Color::White()};
	hedge.SetInstances({&bush, 1});
	hedge.SetDrawn(true);

	ExpectShownAtOnce({
		{"move", [&] { box->GetOwner()->SetLocalPosition(Vec3(2.5f, 1.0f, 0.5f)); }},
		{"turn", [&] { box->GetOwner()->SetLocalRotation(Quat::AngleAxis(40.0f, Vec3::Up())); }},
		{"scale", [&] { box->GetOwner()->SetLocalScale(Vec3(1.0f, 2.0f, 1.0f)); }},
		{"swap mesh", [&] { box->SetMesh(_sphere); }},
		{"cast nothing", [&] { box->SetCastShadows(ShadowCasting::Off); }},
		{"cast only", [&] { box->SetCastShadows(ShadowCasting::ShadowsOnly); }},
		{"cast again", [&] { box->SetCastShadows(ShadowCasting::On); }},
		{"flip", [&] { TurnSheet(awning, false); }},
		{"two sided", [&] { awning->SetCastShadows(ShadowCasting::TwoSided); }},
		{"one sided", [&] { awning->SetCastShadows(ShadowCasting::On); }},
		{"fade", [&] { hedge.SetLODFade(128, false); }},
		{"fade above", [&] { hedge.SetLODFade(128, true); }},
		{"hide", [&] { hedge.SetLODFade(255, false); }},
		{"disable", [&] { box->SetEnabled(false); }},
		{"enable", [&] { box->SetEnabled(true); }},
		{"deactivate", [&] { box->GetOwner()->SetActive(false); }},
		{"activate", [&] { box->GetOwner()->SetActive(true); }},
		{"add", [&] { extra = AddProp(_cube, Vec3(-2.0f, 1.0f, -3.0f)); }},
		{"destroy", [&] { SceneSystem::Destroy(extra->GetOwner()); }},
		{"move instance",
		 [&] {
			 instance.position = Vec3(-3.5f, 1.0f, 2.0f);
			 field->SetInstance(0, instance);
		 }},
		{"add instance",
		 [&] {
			 instance.position = Vec3(-3.5f, 1.0f, -1.0f);
			 field->AddInstance(instance);
		 }},
		{"move instances", [&] { field->GetOwner()->SetLocalPosition(Vec3(0.5f, 0.0f, 0.0f)); }},
		{"hide level", [&] { group->EditLevel(0).screenRelativeHeight = 1.0f; }},
		{"show level", [&] { group->EditLevel(0).screenRelativeHeight = 0.0f; }},
		{"upload vertices",
		 [&] {
			 MeshAsset& mesh = *board.Get();
			 for (MeshVertex& vertex : mesh.vertices) {
				 vertex.position.x *= 0.5f;
			 }
			 RenderSystem::GetDevice()->UploadBuffer(mesh.vertexBuffer,
													 {reinterpret_cast<const u8*>(mesh.vertices.data()), mesh.vertices.size() * sizeof(MeshVertex)});
		 }},
		{"hide sheet", [&] { sheet->SetMesh({}); }},
	});
}

TEST_F(ShadowReuseFixture, LampChangesShowAtOnce) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f), Vec3(1.5f, 1.5f, 1.5f));
	const Handle<Light> lamp = AddLamp(LightType::Spot, Vec3(0.0f, 6.0f, 0.0f));
	Handle<Light> second;
	ExpectShownAtOnce({
		{"move", [&] { lamp->GetOwner()->SetLocalPosition(Vec3(-1.0f, 6.0f, 0.5f)); }},
		{"turn", [&] { lamp->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(0.25f, -1.0f, 0.0f).Normalized())); }},
		{"range", [&] { lamp->SetRange(20.0f); }},
		{"angle", [&] { lamp->SetSpotAngleDeg(110.0f); }},
		{"near plane past the box", [&] { lamp->SetShadowNearPlane(5.75f); }},
		{"near plane", [&] { lamp->SetShadowNearPlane(0.2f); }},
		{"caster bias", [&] { lamp->SetShadowCasterBias(4.0e6f); }},
		{"no caster bias", [&] { lamp->SetShadowCasterBias(0.0f); }},
		{"shadow layers", [&] { lamp->SetShadowLayerMask(2); }},
		{"caster layers", [&] { box->SetRenderingLayerMask(3); }},
		{"point", [&] { lamp->SetLightType(LightType::Point); }},
		{"second lamp", [&] { second = AddLamp(LightType::Spot, Vec3(3.0f, 6.0f, 0.0f)); }},
	});
	Settle();
	SceneSystem::Destroy(second->GetOwner());
	const Shot one = Draw();
	EXPECT_EQ(one.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(one.stats.shadowMapsReused, 6u);
	EXPECT_EQ(Differing(one, DrawEachMap()), 0u);
	Settle();
	lamp->SetIntensity(30.0f);
	const Shot dimmed = Draw();
	EXPECT_EQ(dimmed.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(Differing(dimmed, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, MaterialChangesShowAtOnce) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const u8 solid[4] = {255, 255, 255, 255};
	TestImages::WriteTGA(_root / "Mask.tga", solid);
	Asset* lit = AssetDatabase::LoadAsset(Path("engine://Shaders/Lit.hlsl"));
	Asset* mask = AssetDatabase::LoadAsset(Path("project://Mask.tga"));
	ASSERT_NE(lit, nullptr);
	ASSERT_NE(mask, nullptr);
	MaterialAsset* opaque = LoadMaterial("Opaque.mat", lit->assetId, "");
	MaterialAsset* clipped = LoadMaterial("Clipped.mat", lit->assetId, "\t\"alphaClip\": 0.5");
	ASSERT_NE(opaque, nullptr);
	ASSERT_NE(clipped, nullptr);
	const u8 clear[4] = {255, 255, 255, 0};
	TestImages::WriteTGA(_root / "Clear.tga", clear);
	Asset* hole = AssetDatabase::LoadAsset(Path("project://Clear.tga"));
	ASSERT_NE(hole, nullptr);
	clipped->SetTexture("baseColorTexture", mask->assetId);
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.5f, 0.0f), Vec3(1.5f, 1.5f, 1.5f));
	const Handle<MeshRenderer> awning = AddSheet(Vec3(-3.0f, 2.0f, 0.0f), false);
	awning->SetMaterial(0, Handle<MaterialAsset>(opaque));
	box->SetMaterial(0, Handle<MaterialAsset>(opaque));
	AddLamp(LightType::Point, Vec3(0.0f, 5.0f, 0.0f));
	Settle();
	opaque->SetColor("baseColor", Color(1.0f, 0.2f, 0.2f, 0.25f));
	const Shot tinted = Draw();
	EXPECT_EQ(tinted.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(Differing(tinted, DrawEachMap()), 0u);

	Settle();
	box->SetMaterial(0, Handle<MaterialAsset>(clipped));
	Draw();
	RHI::Device& device = *RenderSystem::GetDevice();
	const RHI::TextureHandle texture = static_cast<TextureAsset*>(mask)->texture;
	ExpectShownAtOnce({
		{"swap texture", [&] { clipped->SetTexture("baseColorTexture", hole->assetId); }},
		{"swap back", [&] { clipped->SetTexture("baseColorTexture", mask->assetId); }},
		{"clip by color", [&] { clipped->SetColor("baseColor", Color(1.0f, 1.0f, 1.0f, 0.25f)); }},
		{"threshold", [&] { clipped->SetAlphaClipThreshold(0.125f); }},
		{"clip by texture", [&] { device.UploadTexture(texture, clear); }},
		{"texture back", [&] { device.UploadTexture(texture, solid); }},
		{"cull off", [&] { opaque->cull = RHI::CullMode::Off; }},
		{"swap material", [&] { awning->SetMaterial(0, Handle<MaterialAsset>(clipped)); }},
	});
	AssetDatabase::UnloadAsset(hole);
	AssetDatabase::UnloadAsset(mask);
	AssetDatabase::UnloadAsset(lit);
}

TEST_F(ShadowReuseFixture, ShaderGlobalsRedrawEachFrame) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Timed.hlsl", TIMED_SHADER);
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Timed.hlsl"));
	ASSERT_NE(shader, nullptr);
	MaterialAsset* timed = LoadMaterial("Timed.mat", shader->assetId, "");
	ASSERT_NE(timed, nullptr);
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.5f, 0.0f));
	box->SetMaterial(0, Handle<MaterialAsset>(timed));
	AddLamp(LightType::Spot, Vec3(0.0f, 6.0f, 0.0f));
	for (u32 frame = 0; frame < 4; ++frame) {
		Draw();
	}
	const Shot before = Draw();
	EXPECT_EQ(before.stats.shadowMapsRendered, 1u);
	ShaderGlobals::SetVector("casterOffset", Vec4(-1.5f, 0.0f, 0.5f, 0.0f));
	const Shot after = Draw();
	EXPECT_EQ(after.stats.shadowMapsRendered, 1u);
	EXPECT_GT(Differing(before, after), 30u);
	EXPECT_EQ(Differing(after, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, ShaderEditShowsAtOnce) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	const auto write = [&](const char* offset) {
		WriteProjectFile("Bent.hlsl", str("#define SHALLTEAR_VERTEX_FUNCTION\n"
										  "#pragma shalltear_template lit\n"
										  "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
										  "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {}\n"
										  "void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n"
										  "\tvertex.positionOS = input.positionOS + float3(") +
										  offset + ", 0.0, 0.0);\n}\n");
	};
	write("0.0");
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Bent.hlsl"));
	ASSERT_NE(shader, nullptr);
	MaterialAsset* bent = LoadMaterial("Bent.mat", shader->assetId, "");
	ASSERT_NE(bent, nullptr);
	AddProp(_cube, Vec3(1.0f, 1.5f, 0.0f))->SetMaterial(0, Handle<MaterialAsset>(bent));
	AddLamp(LightType::Spot, Vec3(0.0f, 6.0f, 0.0f));
	ExpectShownAtOnce({
		{"edit",
		 [&] {
			 write("-1.5");
			 RenderSystem::NotifyShaderFileChanged(str((_root / "Bent.hlsl").generic_string()));
		 }},
	});
}

TEST_F(ShadowReuseFixture, DeformedMeshesRedrawEachFrame) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Asset* material = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
	ASSERT_NE(material, nullptr);
	const Handle<SkinnedMeshRenderer> banner = SceneSystem::CreateObject("Banner", _scene)->AddComponent<SkinnedMeshRenderer>();
	banner->GetOwner()->SetLocalPosition(Vec3(1.0f, 2.0f, 0.0f));
	banner->SetMesh(Handle<MeshAsset>(MakeBoard(true)));
	banner->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(material)));
	banner->SetBlendShapeWeightCount(1);
	AddLamp(LightType::Spot, Vec3(0.0f, 6.0f, 0.0f));
	for (u32 frame = 0; frame < 4; ++frame) {
		Draw();
	}
	const Shot before = Draw();
	banner->SetBlendShapeWeight(0, 100.0f);
	const Shot after = Draw();
	EXPECT_EQ(after.stats.shadowMapsRendered, 1u);
	EXPECT_GT(Differing(before, after), 30u);
	EXPECT_EQ(Differing(after, DrawEachMap()), 0u);
	banner->SetEnabled(false);
	Settle();
}

TEST_F(ShadowReuseFixture, ProceduralCastersRedrawReachedMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Asset* material = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
	ASSERT_NE(material, nullptr);
	const Handle<DriftingCaster> drifting = SceneSystem::CreateObject("Drifting", _scene)->AddComponent<DriftingCaster>();
	drifting->material = Handle<MaterialAsset>(static_cast<MaterialAsset*>(material));
	Asset* lit = AssetDatabase::LoadAsset(Path("engine://Shaders/Lit.hlsl"));
	ASSERT_NE(lit, nullptr);
	MaterialAsset* clear = LoadMaterial("Clear.mat", lit->assetId, "\t\"alphaClip\": 0.5,\n\t\"colors\": { \"baseColor\": [1, 1, 1, 0] }");
	ASSERT_NE(clear, nullptr);
	drifting->center = Vec3(-4.0f, 2.0f, 0.0f);
	AddLamp(LightType::Spot, Vec3(-4.0f, 6.0f, 0.0f))->SetSpotAngleDeg(60.0f);
	AddLamp(LightType::Spot, Vec3(6.0f, 6.0f, 0.0f))->SetSpotAngleDeg(60.0f);
	for (u32 frame = 0; frame < 4; ++frame) {
		Draw();
	}
	const Shot before = Draw();
	EXPECT_EQ(before.stats.shadowMapsRendered, 1u);
	EXPECT_EQ(before.stats.shadowMapsReused, 1u);
	drifting->center = Vec3(-3.5f, 2.0f, 0.5f);
	const Shot after = Draw();
	EXPECT_GT(Differing(before, after), 30u);
	EXPECT_EQ(Differing(after, DrawEachMap()), 0u);

	drifting->revision = 1;
	EXPECT_EQ(Settle().stats.shadowMapsReused, 2u);
	ExpectShownAtOnce({
		{"new revision",
		 [&] {
			 drifting->half = 0.375f;
			 ++drifting->revision;
		 }},
		{"new bounds", [&] { drifting->center = Vec3(-4.0f, 2.0f, 0.0f); }},
		{"one sided", [&] { drifting->casting = ShadowCasting::On; }},
		{"two sided", [&] { drifting->casting = ShadowCasting::TwoSided; }},
	});
	if (CompilerAvailable()) {
		ExpectShownAtOnce({{"new material", [&] { drifting->material = Handle<MaterialAsset>(clear); }}});
	}
	drifting->material = {};
	drifting->revision = 0;
	EXPECT_EQ(Settle().stats.shadowMapsReused, 2u);
	AssetDatabase::UnloadAsset(lit);
}

TEST_F(ShadowReuseFixture, StillViewDrawsNoCascades) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	for (const ShadowFilter filter : {ShadowFilter::PCF, ShadowFilter::Moments}) {
		SCOPED_TRACE(static_cast<u32>(filter));
		UseProfile([&](GraphicsProfile& profile) { profile.shadowFilter = filter; });
		const u32 cascades = DrawEachMap().stats.shadowMapsRendered;
		EXPECT_GE(cascades, 2u);
		EXPECT_EQ(Settle().stats.shadowMapsReused, cascades);
		if (filter == ShadowFilter::Moments) {
			ExpectShownAtOnce({
				{"blur", [&] { UseProfile([](GraphicsProfile& profile) { profile.shadowMomentBlur = 2; }); }, 10},
				{"exponent", [&] { UseProfile([](GraphicsProfile& profile) { profile.shadowMomentPositiveExponent = 4.0f; }); }, 0},
			});
		}
		ExpectShownAtOnce({
			{"move", [&] { box->GetOwner()->SetLocalPosition(Vec3(1.5f, 1.0f, 1.0f)); }},
			{"disable", [&] { box->SetEnabled(false); }},
			{"enable", [&] { box->SetEnabled(true); }},
			{"sun", [&] { sun->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(-0.4f, -1.0f, 0.3f).Normalized())); }},
			{"sun layers", [&] { sun->SetShadowLayerMask(2); }},
			{"all sun layers", [&] { sun->SetShadowLayerMask(~0u); }},
			{"camera", [&] { _eye = DefaultEye + Vec3(1.0f, 0.5f, 0.0f); }},
			{"camera back", [&] { _eye = DefaultEye; }},
			{"sun back", [&] { sun->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(0.4f, -1.0f, 0.3f).Normalized())); }},
			{"box back", [&] { box->GetOwner()->SetLocalPosition(Vec3(1.0f, 1.0f, 0.0f)); }},
			{"caster bias", [&] { sun->SetShadowCasterBias(4.0e6f); }},
			{"no caster bias", [&] { sun->SetShadowCasterBias(0.0f); }},
		});
	}
}

TEST_F(ShadowReuseFixture, MovingCameraReusesCascades) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(4);
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	for (const ShadowFilter filter : {ShadowFilter::PCF, ShadowFilter::Moments}) {
		SCOPED_TRACE(static_cast<u32>(filter));
		UseProfile([&](GraphicsProfile& profile) { profile.shadowFilter = filter; });
		const Totals walk = ExpectSameFrames(50, [&](u32 frame) { WalkCamera(frame); }, 10);
		EXPECT_EQ(walk.fresh, 40u * 4u);
		EXPECT_LT(walk.drawn, walk.fresh / 3);
		EXPECT_LE(walk.most, 2u);
		EXPECT_LT(walk.draws, walk.freshDraws * 2 / 3);
		EXPECT_LT(walk.mostDraws, walk.freshDraws / 40 + 82);
	}
}

TEST_F(ShadowReuseFixture, CameraGlancesMatchFreshMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(2.0f, 6.0f, 1.75f), Vec3(20.0f, 12.0f, 0.5f));
	for (i32 i = 0; i < 80; ++i) {
		AddProp(_cube, Vec3(static_cast<f32>(i % 10) * 1.5f - 4.5f, 0.75f + static_cast<f32>(i / 10) * 1.5f, 1.25f), Vec3(0.5f, 0.5f, 0.5f));
	}
	const Handle<MeshRenderer> aside = AddProp(_cube, Vec3::Zero(), Vec3(0.5f, 1.5f, 0.5f));
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	UseProfile([](GraphicsProfile& profile) { profile.shadowDistance = 8.0f; });
	for (const u32 way : {0u, 1u, 2u}) {
		SCOPED_TRACE(way);
		const Totals glances = ExpectSameFrames(
			88,
			[&](u32 frame) {
				const f32 step = frame % 8 == 7 ? 0.4f * static_cast<f32>(frame / 8) : 0.0f;
				const f32 angle = way == 2 ? step / 8.0f : 0.0f;
				_eye = Vec3(way == 0 ? step : 0.0f, way == 1 ? 3.0f + step : 3.0f, -6.0f);
				_at = _eye + Vec3(std::sin(angle), 0.0f, std::cos(angle));
				aside->GetOwner()->SetLocalPosition(Vec3((frame + 3) / 8 % 2 == 0 ? 6.0f : 6.5f, 4.0f, 1.0f));
			},
			10, 24, 8);
		EXPECT_LT(glances.drawn, way == 2 ? glances.fresh / 5 : glances.fresh / 2);
	}
}

TEST_F(ShadowReuseFixture, CameraWithNoRoomDrawsCascades) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(3);
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const auto pan = [&](u32 frame) {
		_eye = DefaultEye + Vec3(0.03f * static_cast<f32>(frame), 0.0f, 0.0f);
		_at = _eye - DefaultEye;
	};
	const Totals tight = ExpectSameFrames(20, pan, 5);
	EXPECT_EQ(tight.drawn, tight.fresh);
	EXPECT_EQ(tight.draws, tight.freshDraws);
	UseProfile([](GraphicsProfile& profile) { profile.shadowDistance = 12.0f; });
	const auto jump = [&](u32 frame) {
		WalkCamera(frame);
		if (frame % 10 > 4) {
			_eye = _eye + Vec3(3.0f, 2.0f, 0.0f);
			_at = Vec3(0.0f, 0.0f, 1.0f);
		}
	};
	ExpectSameFrames(40, jump, 5);
}

TEST_F(ShadowReuseFixture, MoverRepairsCascadesAndLamps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(3);
	const Handle<MeshRenderer> walker = AddProp(_cube, Vec3::Zero(), Vec3(0.75f, 1.0f, 0.75f));
	const Handle<MeshRenderer> other = AddProp(_cube, Vec3::Zero(), Vec3(0.5f, 1.0f, 0.5f));
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero());
	const Handle<Light> lamp = AddLamp(LightType::Point, Vec3(-1.0f, 5.0f, 0.0f));
	const Handle<Light> spot = AddLamp(LightType::Spot, Vec3(0.0f, 6.0f, 0.0f));
	const auto walk = [&](u32 frame) {
		const f32 t = static_cast<f32>(frame);
		walker->GetOwner()->SetLocalPosition(Vec3(0.08f * t - 1.0f, 1.0f, std::sin(0.2f * t) - 5.0f));
		other->GetOwner()->SetLocalPosition(Vec3(4.0f - 0.06f * t, 1.0f, -3.0f));
		WalkCamera(std::max(frame, 12u) - 12u);
	};
	struct Case {
		const char* name;
		u32 cascades;
		ShadowFilter filter;
		bool point;
	};
	for (const Case& each : {Case{"4 cascades", 4, ShadowFilter::PCF, false}, Case{"1 cascade", 1, ShadowFilter::PCF, false},
							 Case{"4 moment cascades", 4, ShadowFilter::Moments, false}, Case{"1 moment cascade", 1, ShadowFilter::Moments, false},
							 Case{"point", 0, ShadowFilter::PCF, true}, Case{"spot", 0, ShadowFilter::PCF, false}}) {
		SCOPED_TRACE(each.name);
		const bool sunny = each.cascades > 0;
		const Vec3 sunlight = each.filter == ShadowFilter::Moments ? Vec3(0.0f, -1.0f, 0.0f) : Vec3(0.4f, -1.0f, 0.3f);
		sun->GetOwner()->SetLocalRotation(Quat::LookRotation(sunlight.Normalized()));
		sun->SetEnabled(sunny);
		lamp->SetEnabled(each.point);
		spot->SetEnabled(!sunny && !each.point);
		other->SetEnabled(sunny || each.point);
		UseProfile([&](GraphicsProfile& profile) {
			profile.shadowFilter = each.filter;
			profile.shadowMomentBlur = 2;
			profile.shadowCascades = sunny ? each.cascades : 4u;
		});
		const Totals totals = ExpectSameFrames(30, walk, 12);
		EXPECT_LT(totals.draws, totals.freshDraws * 3 / 4);
	}
}

TEST_F(ShadowReuseFixture, SlowSunReusesCascades) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(4);
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const auto turn = [&](f32 step) {
		return [&, step](u32 frame) {
			const f32 angle = 0.6f + step * static_cast<f32>(frame);
			sun->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(0.5f * std::cos(angle), -1.0f, 0.5f * std::sin(angle)).Normalized()));
			WalkCamera(frame);
		};
	};
	const Totals slow = ExpectSameFrames(50, turn(4.0e-5f), 10, 24);
	EXPECT_LT(slow.drawn, slow.fresh / 3);
	const Totals fast = ExpectSameFrames(20, turn(0.01f), 10);
	EXPECT_EQ(fast.drawn, fast.fresh);
}

TEST_F(ShadowReuseFixture, MovedVerticesNeverRepairMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Aside.hlsl", "#define SHALLTEAR_VERTEX_FUNCTION\n"
								   "#pragma shalltear_template lit\n"
								   "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; float4 aside; };\n"
								   "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {}\n"
								   "void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n"
								   "\tvertex.positionOS = input.positionOS + aside.xyz;\n}\n");
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Aside.hlsl"));
	ASSERT_NE(shader, nullptr);
	MaterialAsset* aside = LoadMaterial("Aside.mat", shader->assetId, "\t\"colors\": { \"aside\": [-2, 0, 0, 0] }");
	ASSERT_NE(aside, nullptr);
	const Handle<MeshRenderer> shifted = AddProp(_cube, Vec3(1.5f, 1.5f, 0.0f));
	shifted->SetMaterial(0, Handle<MaterialAsset>(aside));
	const Handle<MeshRenderer> walker = AddProp(_sphere, Vec3(-1.0f, 1.0f, 0.0f), Vec3(0.5f, 1.5f, 0.5f));
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const Handle<Light> lamp = AddLamp(LightType::Spot, Vec3(-0.5f, 6.0f, 0.0f));
	for (const bool sunny : {true, false}) {
		SCOPED_TRACE(sunny);
		sun->SetEnabled(sunny);
		lamp->SetEnabled(!sunny);
		WalkCamera(0);
		const auto walkerMoves = [&](u32 frame) {
			walker->GetOwner()->SetLocalPosition(Vec3(-1.5f + 0.1f * static_cast<f32>(frame), 1.0f, 0.0f));
			shifted->GetOwner()->SetLocalPosition(Vec3(1.5f, 1.5f, 0.0f));
		};
		ExpectSameFrames(20, walkerMoves, 10);
		const auto shiftedMoves = [&](u32 frame) { shifted->GetOwner()->SetLocalPosition(Vec3(1.5f, 1.5f, 0.1f * static_cast<f32>(frame))); };
		ExpectSameFrames(20, shiftedMoves, 10);
	}
}

TEST_F(ShadowReuseFixture, LooseBoundsNeverRepairMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	Asset* material = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
	ASSERT_NE(material, nullptr);
	AddCrates(2);
	const Handle<DriftingCaster> drifting = SceneSystem::CreateObject("Drifting", _scene)->AddComponent<DriftingCaster>();
	drifting->material = Handle<MaterialAsset>(static_cast<MaterialAsset*>(material));
	drifting->half = 2.0f;
	MeshAsset* board = MakeBoard(false);
	board->bounds = AABB();
	const Handle<MeshRenderer> plank = AddProp(Handle<MeshAsset>(board), Vec3(0.0f, 4.0f, 0.0f), Vec3(1.5f, 1.0f, 1.5f));
	plank->SetMaterial(0, drifting->material);
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const Handle<Light> lamp = AddLamp(LightType::Spot, Vec3(0.0f, 9.0f, 0.0f));
	for (const bool sunny : {true, false}) {
		for (const bool procedural : {true, false}) {
			SCOPED_TRACE(static_cast<u32>(sunny) * 2 + static_cast<u32>(procedural));
			sun->SetEnabled(sunny);
			lamp->SetEnabled(!sunny);
			drifting->SetEnabled(procedural);
			plank->SetEnabled(!procedural);
			WalkCamera(0);
			const Totals drift = ExpectSameFrames(
				24,
				[&](u32 frame) {
					const f32 x = -1.5f + 0.12f * static_cast<f32>(std::max(frame, 10u));
					drifting->center = Vec3(x, 3.0f, 0.5f);
					plank->GetOwner()->SetLocalPosition(Vec3(x, 3.0f, 0.5f));
				},
				11);
			EXPECT_GE(drift.drawn, 13u);
		}
	}
}

TEST_F(ShadowReuseFixture, CrowdDrawsEachCascade) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	std::vector<Handle<MeshRenderer>> crowd;
	for (i32 i = 0; i < 100; ++i) {
		crowd.push_back(AddProp(_cube, Vec3(static_cast<f32>(i % 10) - 4.5f, 0.5f, static_cast<f32>(i / 10) - 4.5f), Vec3(0.25f, 1.0f, 0.25f)));
	}
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const Totals totals = ExpectSameFrames(
		30,
		[&](u32 frame) {
			for (u32 i = 0; i < crowd.size(); ++i) {
				const Vec3 at = crowd[i]->GetOwner()->GetLocalPosition();
				crowd[i]->GetOwner()->SetLocalPosition(Vec3(at.x, 0.5f + 0.01f * static_cast<f32>((frame + i) % 20), at.z));
			}
			WalkCamera(frame);
		},
		10);
	EXPECT_EQ(totals.drawn, totals.fresh);
	EXPECT_EQ(totals.draws, totals.freshDraws);
}

TEST_F(ShadowReuseFixture, RolledCameraDrawsCascadesAgain) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(0.0f, 1.0f, 7.0f));
	AddProp(_cube, Vec3(0.0f, 1.0f, -7.0f));
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.0f));
	_eye = Vec3(0.0f, 12.0f, 0.0f);
	_up = Vec3(0.0f, 0.0f, 1.0f);
	Settle();
	_up = Vec3(1.0f, 0.0f, 0.0f);
	const Shot rolled = Draw();
	EXPECT_GT(rolled.stats.shadowMapsRendered, 0u);
	EXPECT_EQ(Differing(rolled, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, ZoomedCameraDrawsCascadesAgain) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(3);
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	WalkCamera(0);
	const auto zoom = [&](u32 frame) { _fov = 55.0f - 0.5f * static_cast<f32>(std::clamp(frame, 12u, 24u) - 12u); };
	const Totals totals = ExpectSameFrames(40, zoom, 10);
	EXPECT_EQ(totals.reused[11], 4u);
	EXPECT_EQ(totals.reused[18], 0u);
	EXPECT_EQ(totals.reused[39], 4u);
}

TEST_F(ShadowReuseFixture, CascadeCountChangesDrawEachMap) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const Shot four = Settle();
	EXPECT_EQ(four.stats.shadowMapsReused, 4u);
	UseProfile([](GraphicsProfile& profile) { profile.shadowCascades = 1; });
	EXPECT_EQ(Settle().stats.shadowMapsReused, 1u);
	UseProfile([](GraphicsProfile& profile) { profile.shadowCascades = 4; });
	const Shot again = Draw();
	EXPECT_EQ(again.stats.shadowMapsRendered, 4u);
	EXPECT_EQ(Differing(again, four), 0u);
}

TEST_F(ShadowReuseFixture, ObjectMapMembersLeaveCascadesAlone) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(-2.0f, 1.0f, 0.0f));
	const Handle<MeshRenderer> hero = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	EXPECT_EQ(Settle().stats.shadowMapsReused, 4u);
	const Handle<ObjectShadow> shadow = hero->GetOwner()->AddComponent<ObjectShadow>();
	const Shot member = Draw();
	EXPECT_GT(member.stats.shadowMapsRendered, 1u);
	EXPECT_EQ(Differing(member, DrawEachMap()), 0u);
	for (u32 frame = 0; frame < 3; ++frame) {
		Draw();
	}
	const Shot before = Draw();
	EXPECT_EQ(before.stats.shadowMapsRendered, 1u);
	EXPECT_EQ(before.stats.shadowMapsReused, 4u);
	hero->GetOwner()->SetLocalPosition(Vec3(1.5f, 1.0f, 1.0f));
	const Shot moved = Draw();
	EXPECT_EQ(moved.stats.shadowMapsRendered, 1u);
	EXPECT_EQ(moved.stats.shadowMapsReused, 4u);
	EXPECT_GT(Differing(before, moved), 30u);
	EXPECT_EQ(Differing(moved, DrawEachMap()), 0u);
	shadow->SetEnabled(false);
	const Shot left = Draw();
	EXPECT_EQ(Differing(left, DrawEachMap()), 0u);
	shadow->SetEnabled(true);
	AddLamp(LightType::Spot, Vec3(-9.0f, 3.0f, 9.0f))->SetRange(3.0f);
	ExpectSameFrames(6, [](u32) {}, 0);
}

TEST_F(ShadowReuseFixture, LampBackInViewDrawsNoMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(0.0f, 5.0f, 0.0f))->SetRange(8.0f);
	const Handle<Light> distant = AddLamp(LightType::Spot, Vec3(0.0f, 9.0f, 80.0f));
	distant->SetRange(8.0f);
	const auto lookAway = [&] {
		_eye = Vec3(0.0f, 9.0f, 60.0f);
		_at = Vec3(0.0f, 9.0f, 90.0f);
		EXPECT_EQ(Draw().stats.shadowLights, distant->IsEnabledSelf() ? 1u : 0u);
	};
	const auto lookBack = [&] {
		_eye = DefaultEye;
		_at = Vec3::Zero();
		return Draw();
	};
	for (const bool lit : {false, true}) {
		SCOPED_TRACE(lit);
		distant->SetEnabled(lit);
		box->GetOwner()->SetLocalPosition(Vec3(1.0f, 1.0f, 0.0f));
		const Shot seen = Settle();
		for (u32 frame = 0; frame < 4; ++frame) {
			lookAway();
		}
		const Shot back = lookBack();
		EXPECT_EQ(back.stats.shadowMapsRendered, 0u);
		EXPECT_EQ(back.stats.shadowMapsReused, 1u);
		EXPECT_EQ(Differing(back, seen), 0u);
		lookAway();
		box->GetOwner()->SetLocalPosition(Vec3(-1.0f, 1.0f, 0.5f));
		lookAway();
		const Shot moved = lookBack();
		EXPECT_EQ(moved.stats.shadowMapsRendered, 1u);
		EXPECT_GT(Differing(moved, seen), 30u);
		EXPECT_EQ(Differing(moved, DrawEachMap()), 0u);
	}
}

TEST_F(ShadowReuseFixture, SkippedViewDrawsMapsAgain) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(0.0f, 5.0f, 0.0f));
	const Shot before = Settle();
	const ViewTargetId other = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(other, INVALID_VIEW_TARGET);
	for (u32 frame = 0; frame < 3; ++frame) {
		RenderSystem::SubmitView(other, View());
		RenderSystem::RenderAll();
	}
	box->GetOwner()->SetLocalPosition(Vec3(-1.0f, 1.0f, 0.5f));
	const Shot after = Draw();
	EXPECT_EQ(after.stats.shadowMapsReused, 0u);
	EXPECT_GT(Differing(before, after), 30u);
	EXPECT_EQ(Differing(after, DrawEachMap()), 0u);
	RenderSystem::DestroyViewTarget(other);
}

TEST_F(ShadowReuseFixture, BoxLeavingNewCascadesTakesItsShadow) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	_floor->SetCastShadows(ShadowCasting::Off);
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(-8.0f, 4.0f, -4.0f))->SetRange(5.0f);
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	_at = Vec3(120.0f, 0.0f, 0.0f);
	_eye = DefaultEye + _at;
	Settle();
	_at = Vec3::Zero();
	_eye = DefaultEye;
	const Shot shadowed = Draw();
	EXPECT_EQ(shadowed.stats.shadowMapsReused, 0u);
	box->GetOwner()->SetLocalPosition(Vec3(200.0f, 1.0f, 0.0f));
	const Shot gone = Draw();
	EXPECT_GT(Differing(shadowed, gone), 30u);
	EXPECT_EQ(Differing(gone, DrawEachMap()), 0u);
	const auto hop = [&](u32 frame) { box->GetOwner()->SetLocalPosition(Vec3(frame % 2 == 0 ? 1.0f : -3.0f, 1.0f, 0.0f)); };
	ExpectSameFrames(8, hop, 0);
}

TEST_F(ShadowReuseFixture, BoxLeavingWithoutSunTakesItsShadow) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	_floor->SetCastShadows(ShadowCasting::Off);
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Spot, Vec3(-8.0f, 4.0f, -4.0f))->SetRange(5.0f);
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	const Shot shadowed = Settle();
	sun->SetEnabled(false);
	Draw();
	box->GetOwner()->SetLocalPosition(Vec3(200.0f, 1.0f, 0.0f));
	Draw();
	sun->SetEnabled(true);
	const Shot gone = Draw();
	EXPECT_GT(Differing(shadowed, gone), 30u);
	EXPECT_EQ(Differing(gone, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, ViewsReuseTheirMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 2048; });
	const Handle<MeshRenderer> box = AddProp(_cube, Vec3(1.0f, 0.5f, 0.0f));
	AddLamp(LightType::Point, Vec3(0.0f, 3.0f, 0.0f))->SetRange(6.0f);
	AddLamp(LightType::Spot, Vec3(3.0f, 3.5f, 0.0f))->SetRange(6.0f);
	const ViewTargetId second = RenderSystem::CreateViewTarget(ViewSize);
	ASSERT_NE(second, INVALID_VIEW_TARGET);
	auto drawBoth = [&](Shot& a, Shot& b) {
		SceneSystem::EndFrame();
		RenderSystem::SubmitView(_target, View());
		ViewDesc other = View();
		const Vec3 eye(8.0f, 7.0f, 6.0f);
		other.view = Mat4::LookAt(eye, Vec3::Zero());
		other.cameraPosition = eye;
		RenderSystem::SubmitView(second, other);
		RenderSystem::RenderAll();
		a.stats = RenderSystem::GetStats();
		b.stats = a.stats;
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_target, a.pixels, a.size));
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(second, b.pixels, b.size));
	};
	Shot a[5];
	Shot b[5];
	for (u32 frame = 0; frame < 4; ++frame) {
		drawBoth(a[frame], b[frame]);
	}
	EXPECT_EQ(a[3].stats.shadowMapsRendered, 0u);
	EXPECT_EQ(a[3].stats.shadowMapsReused, 14u);
	box->GetOwner()->SetLocalPosition(Vec3(1.5f, 0.5f, 1.0f));
	drawBoth(a[4], b[4]);
	EXPECT_GT(a[4].stats.shadowMapsRendered, 1u);
	EXPECT_GT(Differing(a[3], a[4]), 30u);
	EXPECT_GT(Differing(b[3], b[4]), 30u);
	Shot freshA;
	Shot freshB;
	GraphicsInternal::SetShadowMapReuse(false);
	drawBoth(freshA, freshB);
	EXPECT_EQ(Differing(a[4], freshA), 0u);
	EXPECT_EQ(Differing(b[4], freshB), 0u);
	RenderSystem::DestroyViewTarget(second);
}

TEST_F(ShadowReuseFixture, AtlasChangesDrawEachMap) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddProp(_cube, Vec3(1.0f, 1.0f, 0.0f));
	AddLamp(LightType::Point, Vec3(0.0f, 5.0f, 0.0f));
	AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f));
	AddProp(_cube, Vec3(-4.0f, 0.25f, 0.0f), Vec3(0.5f, 0.5f, 0.5f));
	AddLamp(LightType::Spot, Vec3(-4.25f, 1.25f, 0.0f))->SetRange(1.5f);
	const u32 maps = DrawEachMap().stats.shadowMapsRendered;
	Settle();
	for (const f32 distance : {40.0f, 0.0f, 40.0f}) {
		SCOPED_TRACE(distance);
		UseProfile([distance](GraphicsProfile& profile) {
			profile.shadowAtlasSize = 2048;
			profile.shadowDistance = distance;
		});
		const Shot changed = Draw();
		EXPECT_EQ(changed.stats.shadowMapsRendered, distance > 0.0f ? maps : 0u);
		EXPECT_EQ(changed.stats.shadowMapsReused, 0u);
		EXPECT_EQ(Differing(changed, DrawEachMap()), 0u);
	}
	const Shot settled = Settle();
	RenderSystem::GetDevice()->SimulateLoss();
	Draw();
	for (u32 frame = 0; frame < 4 && RenderSystem::GetDevice()->IsLost(); ++frame) {
		Draw();
	}
	ASSERT_FALSE(RenderSystem::GetDevice()->IsLost());
	const Shot recovered = Draw();
	EXPECT_EQ(Differing(recovered, settled), 0u);
	EXPECT_EQ(Differing(recovered, DrawEachMap()), 0u);
}

TEST_F(ShadowReuseFixture, RecoveredDeviceDrawsEmptyMapsAgain) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	_floor->SetCastShadows(ShadowCasting::Off);
	AddLamp(LightType::Spot, Vec3(0.0f, 5.0f, 0.0f));
	EXPECT_EQ(Settle().stats.shadowMapsReused, 1u);
	RenderSystem::GetDevice()->SimulateLoss();
	Shot first = Draw();
	for (u32 frame = 0; frame < 4 && first.stats.shadowLights == 0; ++frame) {
		first = Draw();
	}
	EXPECT_EQ(first.stats.shadowMapsRendered, 1u);
	EXPECT_EQ(first.stats.shadowMapsReused, 0u);
}

TEST_F(ShadowReuseFixture, CrowdedAtlasMatchesFreshMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	std::vector<Handle<Light>> lamps;
	for (i32 i = 0; i < 9; ++i) {
		const Vec3 at(static_cast<f32>(i % 3) * 5.0f - 5.0f, 4.0f, static_cast<f32>(i / 3) * 5.0f - 5.0f);
		AddProp(_cube, at + Vec3(1.0f, -3.0f, 0.5f));
		lamps.push_back(AddLamp(i % 2 == 0 ? LightType::Point : LightType::Spot, at));
	}
	u32 drawn = 0;
	u32 reused = 0;
	std::vector<Shot> shots;
	const auto play = [&](u32 frame) {
		for (u32 lamp = 0; lamp < lamps.size(); ++lamp) {
			lamps[lamp]->SetEnabled((lamp + frame / 3) % 4 != 0);
		}
		_eye = frame / 5 % 2 == 0 ? DefaultEye : Vec3(4.0f, 12.0f, 6.0f);
	};
	const auto drawUnlit = [&] {
		for (const Handle<Light>& lamp : lamps) {
			lamp->SetEnabled(false);
		}
		EXPECT_EQ(Draw().stats.shadowLights, 0u);
	};
	drawUnlit();
	for (u32 frame = 0; frame < 40; ++frame) {
		play(frame);
		shots.push_back(Draw());
		drawn += shots.back().stats.shadowMapsRendered;
		reused += shots.back().stats.shadowMapsReused;
	}
	EXPECT_GT(drawn, 80u);
	EXPECT_GT(reused, 80u);
	drawUnlit();
	for (u32 frame = 0; frame < shots.size(); ++frame) {
		play(frame);
		const Shot fresh = DrawEachMap();
		EXPECT_EQ(shots[frame].stats.shadowMapsRendered + shots[frame].stats.shadowMapsReused, fresh.stats.shadowMapsRendered);
		EXPECT_EQ(shots[frame].stats.shadowLightsDropped, fresh.stats.shadowLightsDropped);
		EXPECT_LE(Differing(shots[frame], fresh, 2), EDGE_PIXELS) << "frame " << frame;
	}
}

TEST_F(ShadowReuseFixture, RandomWalksMatchFreshMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	AddCrates(3);
	std::vector<Handle<MeshRenderer>> walkers;
	for (i32 i = 0; i < 6; ++i) {
		walkers.push_back(AddProp(i % 2 == 0 ? _cube : _sphere, Vec3::Zero(), Vec3(0.5f, 1.5f, 0.5f)));
	}
	const Handle<Light> sun = AddLamp(LightType::Directional, Vec3::Zero());
	const Handle<Light> lamp = AddLamp(LightType::Point, Vec3(2.0f, 4.0f, -2.0f));
	std::mt19937 random;
	Vec3 eye;
	Vec2 turn;
	std::vector<Vec3> at;
	std::vector<Vec3> speed;
	auto pick = [&](f32 range) { return (static_cast<f32>(random() % 2001) / 1000.0f - 1.0f) * range; };
	const auto step = [&](u32 frame) {
		if (frame == 0) {
			random.seed(20261222);
			eye = Vec3(0.0f, 3.0f, -10.0f);
			turn = Vec2(0.0f, -0.25f);
			at.assign(walkers.size(), Vec3());
			speed.assign(walkers.size(), Vec3());
			for (Vec3& place : at) {
				place = Vec3(pick(6.0f), 0.75f, pick(6.0f));
			}
			for (const Handle<MeshRenderer>& walker : walkers) {
				walker->SetEnabled(true);
			}
			lamp->SetEnabled(true);
		}
		for (size_t i = 0; i < walkers.size(); ++i) {
			if (random() % 10 == 0) {
				speed[i] = random() % 3 == 0 ? Vec3() : Vec3(pick(0.08f), 0.0f, pick(0.08f));
			}
			at[i] = at[i] + speed[i];
			walkers[i]->GetOwner()->SetLocalPosition(at[i]);
		}
		if (random() % 20 == 0) {
			const Handle<MeshRenderer>& walker = walkers[random() % walkers.size()];
			walker->SetEnabled(!walker->IsEnabledSelf());
		}
		if (random() % 25 == 0) {
			lamp->SetEnabled(!lamp->IsEnabledSelf());
		}
		if (frame / 12 % 3 != 2) {
			eye = eye + Vec3(pick(0.05f), pick(0.02f), pick(0.05f));
			turn = turn + Vec2(pick(0.02f), pick(0.005f));
		}
		if (random() % 30 == 0) {
			eye = Vec3(pick(8.0f), 3.0f, pick(8.0f));
			turn = Vec2(pick(3.0f), -0.3f);
		}
		_eye = eye;
		_at = eye + Vec3(std::sin(turn.x), turn.y, std::cos(turn.x));
		sun->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(0.4f + 0.05f * static_cast<f32>(frame / 40), -1.0f, 0.3f).Normalized()));
	};
	for (const ShadowFilter filter : {ShadowFilter::PCF, ShadowFilter::Moments}) {
		SCOPED_TRACE(static_cast<u32>(filter));
		UseProfile([&](GraphicsProfile& profile) { profile.shadowFilter = filter; });
		const Totals totals = ExpectSameFrames(80, step, 0, 24);
		EXPECT_LT(totals.drawn, totals.fresh);
	}
}

TEST_F(ShadowReuseFixture, RandomChangesMatchFreshMaps) {
	BuildRoom();
	if (IsSkipped() || HasFatalFailure()) {
		return;
	}
	constexpr u32 FRAMES = 30;
	auto play = [&](bool reuse, bool sparse, std::vector<Shot>& shots) {
		RenderSystem::DestroyViewTarget(_target);
		_target = RenderSystem::CreateViewTarget(ViewSize);
		GraphicsInternal::SetShadowMapReuse(reuse);
		_floor->SetCastShadows(sparse ? ShadowCasting::Off : ShadowCasting::On);
		std::mt19937 random(sparse ? 20261222 : 1582329092);
		std::vector<Handle<MeshRenderer>> props;
		std::vector<Handle<Light>> lamps;
		auto step = [&](u32 count) { return static_cast<f32>(random() % count); };
		auto place = [&] { return Vec3(step(17) * 0.5f - 4.0f, 0.5f + step(5) * 0.5f, step(17) * 0.5f - 4.0f); };
		for (u32 i = 0; i < (sparse ? 3u : 10u); ++i) {
			props.push_back(AddProp(i % 2 == 0 ? _cube : _sphere, place()));
		}
		for (u32 i = 0; i < 3; ++i) {
			lamps.push_back(AddLamp(i == 0 ? LightType::Point : LightType::Spot, Vec3(step(9) - 4.0f, 6.0f, step(9) - 4.0f)));
		}
		lamps.push_back(AddLamp(LightType::Directional, Vec3::Zero(), Vec3(0.4f, -1.0f, 0.3f)));
		for (u32 frame = 0; frame < (sparse ? 3 * FRAMES : FRAMES); ++frame) {
			const u32 pick = random() % static_cast<u32>(props.size());
			const u32 lamp = random() % 3;
			switch (random() % 12) {
			case 0:
			case 1:
				props[pick]->GetOwner()->SetLocalPosition(place());
				break;
			case 2:
				props[pick]->SetEnabled(!props[pick]->IsEnabledSelf());
				break;
			case 3:
				props[pick]->SetMesh(random() % 2 == 0 ? _cube : _sphere);
				break;
			case 4:
				SceneSystem::Destroy(props[pick]->GetOwner());
				props[pick] = AddProp(_cube, place());
				break;
			case 5:
				lamps[lamp]->GetOwner()->SetLocalPosition(Vec3(step(9) - 4.0f, 6.0f, step(9) - 4.0f));
				break;
			case 6:
				lamps[lamp]->SetEnabled(!lamps[lamp]->IsEnabledSelf());
				break;
			case 7:
				if (sparse) {
					_eye = DefaultEye + Vec3(step(5), step(3), 0.0f);
				}
				break;
			case 8:
				if (sparse) {
					lamps.back()->GetOwner()->SetLocalRotation(Quat::LookRotation(Vec3(step(3) * 0.25f, -1.0f, 0.3f).Normalized()));
				}
				break;
			case 9:
				if (sparse) {
					lamps.back()->SetEnabled(!lamps.back()->IsEnabledSelf());
				}
				break;
			default:
				break;
			}
			shots.push_back(Draw());
		}
		for (const Handle<MeshRenderer>& prop : props) {
			SceneSystem::Destroy(prop->GetOwner());
		}
		for (const Handle<Light>& light : lamps) {
			SceneSystem::Destroy(light->GetOwner());
		}
		SceneSystem::EndFrame();
		_eye = DefaultEye;
	};
	for (const bool sparse : {false, true}) {
		SCOPED_TRACE(sparse);
		std::vector<Shot> fresh;
		std::vector<Shot> reused;
		play(false, sparse, fresh);
		play(true, sparse, reused);
		u32 maps = 0;
		for (u32 frame = 0; frame < fresh.size(); ++frame) {
			EXPECT_LE(Differing(fresh[frame], reused[frame], 2), EDGE_PIXELS) << "frame " << frame;
			EXPECT_EQ(fresh[frame].stats.shadowMapsRendered, reused[frame].stats.shadowMapsRendered + reused[frame].stats.shadowMapsReused);
			maps += reused[frame].stats.shadowMapsReused;
		}
		EXPECT_GT(maps, FRAMES * 3);
	}
}
