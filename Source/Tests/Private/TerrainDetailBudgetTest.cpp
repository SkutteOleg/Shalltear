#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"
#include "ThreadAllocationWatch.h"

#include "Details/DetailField.h"
#include "Store/PageStore.h"

#include <algorithm>
#include <limits>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr i32 HALF_TILES = 4;
	constexpr f64 SETTLE_SECONDS = 20.0;

	Vec3 Eye(f64 x, f64 z) {
		return Vec3{static_cast<f32>(x), static_cast<f32>(ModelHeight(x, z) + 2.0), static_cast<f32>(z)};
	}

	DetailRule Grass(u32 seed) {
		DetailRule rule;
		rule.density = 4.0f;
		rule.seed = seed;
		return rule;
	}

	struct Spread {
		u32 held = 0;
		u32 rejected = 0;
		f32 farthestHeld = 0.0f;
		f32 nearestRejected = std::numeric_limits<f32>::max();
	};

	class Meadow {
	public:
		Meadow() : _source(ModelGrid(), HALF_TILES), _store(_source, StoreSettings{}), _field(_source, _store) {
			_source.SetDetails([](u16, i64, i64) { return u8{255}; }, 1);
		}

		bool Initialize() { return _store.Initialize(); }

		bool Settle(const Vec3& view, std::span<const DetailRule> rules, const DetailSettings& settings) {
			const StoreViewer viewer{view, 1.0f};
			return _store.Finish({&viewer, 1}, SETTLE_SECONDS) && _field.Finish({&view, 1}, rules, settings, nullptr, SETTLE_SECONDS);
		}

		Spread Measure() const {
			Spread spread;
			for (const auto& [id, patch] : _field.GetPatches()) {
				if (!patch.chunks.empty()) {
					++spread.held;
					spread.farthestHeld = std::max(spread.farthestHeld, patch.distance);
				} else if (patch.rejected) {
					++spread.rejected;
					spread.nearestRejected = std::min(spread.nearestRejected, patch.distance);
				}
			}
			return spread;
		}

		DetailField& GetField() { return _field; }
	private:
		FunctionSource _source;
		PageStore _store;
		DetailField _field;
	};

} // anonymous namespace

TEST(TerrainDetailBudgetTest, FarthestPatchGoesFirst) {
	Meadow meadow;
	ASSERT_TRUE(meadow.Initialize());
	const DetailRule rules[] = {Grass(3)};
	const Vec3 eye = Eye(700.0, 300.0);
	ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
	const Spread roomy = meadow.Measure();
	ASSERT_GT(roomy.held, 20u);
	EXPECT_EQ(roomy.rejected, 0u);

	DetailSettings tight;
	tight.budget = meadow.GetField().GetCounters().chunks / 2 * DETAIL_CHUNK;
	ASSERT_TRUE(meadow.Settle(eye, rules, tight));
	const Spread halved = meadow.Measure();
	EXPECT_GT(halved.held, roomy.held / 3);
	EXPECT_LT(halved.held, roomy.held);
	EXPECT_GT(halved.rejected, 0u);
	EXPECT_LE(halved.farthestHeld, halved.nearestRejected);

	const u64 dropped = meadow.GetField().GetCounters().dropped;
	ASSERT_TRUE(meadow.Settle(Eye(748.0, 300.0), rules, tight));
	const Spread moved = meadow.Measure();
	EXPECT_GT(meadow.GetField().GetCounters().dropped, dropped);
	EXPECT_GT(moved.rejected, 0u);
	EXPECT_LE(moved.farthestHeld, moved.nearestRejected);
}

TEST(TerrainDetailBudgetTest, SteadyFrameAllocatesNothing) {
	Meadow meadow;
	ASSERT_TRUE(meadow.Initialize());
	const DetailRule rules[] = {Grass(3)};
	const Vec3 eye = Eye(700.0, 300.0);
	const DetailSettings settings;
	ASSERT_TRUE(meadow.Settle(eye, rules, settings));
	const DetailCounters settled = meadow.GetField().GetCounters();
	ASSERT_GT(settled.instances, 0u);

	ThreadAllocationWatch::Watch(std::this_thread::get_id());
	for (u32 tick = 0; tick < 120; ++tick) {
		meadow.GetField().Tick({&eye, 1}, rules, settings, nullptr);
	}
	ThreadAllocationWatch::Stop();
	EXPECT_EQ(ThreadAllocationWatch::GetCount(), 0u);
	EXPECT_EQ(meadow.GetField().GetCounters().generations, settled.generations);
	EXPECT_EQ(meadow.GetField().GetCounters().instances, settled.instances);
}

TEST(TerrainDetailBudgetTest, RuleChangeMakesPatchesAgain) {
	Meadow meadow;
	ASSERT_TRUE(meadow.Initialize());
	const Vec3 eye = Eye(700.0, 300.0);
	const DetailRule first[] = {Grass(3)};
	ASSERT_TRUE(meadow.Settle(eye, first, DetailSettings{}));
	const DetailCounters settled = meadow.GetField().GetCounters();
	const u32 patches = meadow.Measure().held;
	ASSERT_GT(patches, 0u);

	ASSERT_TRUE(meadow.Settle(eye, first, DetailSettings{}));
	EXPECT_EQ(meadow.GetField().GetCounters().generations, settled.generations);

	const DetailRule second[] = {Grass(4)};
	ASSERT_TRUE(meadow.Settle(eye, second, DetailSettings{}));
	EXPECT_GE(meadow.GetField().GetCounters().generations, settled.generations + patches);
	EXPECT_EQ(meadow.Measure().held, patches);
}

TEST(TerrainDetailBudgetTest, RemovedKindFreesItsChunks) {
	Meadow meadow;
	ASSERT_TRUE(meadow.Initialize());
	const Vec3 eye = Eye(700.0, 300.0);
	const DetailRule rules[] = {Grass(3)};
	ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
	ASSERT_GT(meadow.GetField().GetCounters().chunks, 0u);

	DetailRule freed = Grass(3);
	freed.density = 0.0f;
	ASSERT_TRUE(meadow.Settle(eye, {&freed, 1}, DetailSettings{}));
	EXPECT_EQ(meadow.GetField().GetCounters().chunks, 0u);
	EXPECT_EQ(meadow.GetField().GetCounters().instances, 0u);
	EXPECT_TRUE(meadow.GetField().GetPatches().empty());
}

#endif
