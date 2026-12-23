#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"
#include "ThreadAllocationWatch.h"

#include "Details/DetailField.h"
#include "Store/PageStore.h"

#include "Shalltear/Core/Jobs/JobSystem.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <set>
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

	class MeadowSource : public FunctionSource {
	public:
		using FunctionSource::FunctionSource;

		u64 GetEditSerial() const override { return _serial; }
		bool ListEdits(u64, Vector<PageEdit>& out) const override {
			out.clear();
			if (_edit) {
				out.push_back(*_edit);
			}
			return _edit.has_value();
		}
		bool ReadDetails(PageKey key, Vector<PageDetailPlane>& out) override {
			return !_failing.load() && _failingThread.load() != std::this_thread::get_id() && FunctionSource::ReadDetails(key, out);
		}

		void Replace(std::function<u8(u16, i64, i64)> density, std::optional<PageEdit> edit = std::nullopt) {
			SetDetails(std::move(density), 1);
			_edit = edit;
			++_serial;
		}
		void SetFailing(bool failing) { _failing.store(failing); }
		void FailOnThread(std::thread::id thread) { _failingThread.store(thread); }
	private:
		u64 _serial = 0;
		std::optional<PageEdit> _edit;
		std::atomic<bool> _failing{false};
		std::atomic<std::thread::id> _failingThread{std::thread::id{}};
	};

	struct Workers {
		Workers() { JobSystem::Initialize(); }
		~Workers() { JobSystem::Terminate(); }
	};

	u8 UnevenDensity(u16, i64 x, i64 z) {
		const u64 patch = static_cast<u64>(x >> 5) * 7u + static_cast<u64>(z >> 5) * 13u;
		return static_cast<u8>(60 + patch % 4 * 65);
	}

	struct Spread {
		u32 held = 0;
		u32 rejected = 0;
		f32 farthestHeld = 0.0f;
		f32 nearestRejected = std::numeric_limits<f32>::max();
	};

	class Meadow {
	public:
		explicit Meadow(std::function<u8(u16, i64, i64)> density = [](u16, i64, i64) { return u8{255}; })
			: _source(ModelGrid(), HALF_TILES), _store(_source, StoreSettings{}), _field(_source, _store) {
			_source.SetDetails(std::move(density), 1);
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

		std::set<u64> Held() const {
			std::set<u64> held;
			for (const auto& [id, patch] : _field.GetPatches()) {
				if (!patch.chunks.empty()) {
					held.insert(id);
				}
			}
			return held;
		}

		u32 CountFitting() const {
			u32 fitting = 0;
			for (const auto& [id, patch] : _field.GetPatches()) {
				if (!patch.rejected) {
					continue;
				}
				u32 room = _field.GetChunkCapacity();
				for (const auto& [otherId, other] : _field.GetPatches()) {
					room -= other.distance <= patch.distance ? static_cast<u32>(other.chunks.size()) : 0u;
				}
				fitting += room >= patch.needed;
			}
			return fitting;
		}

		u64 CountGenerations(const Vec3& view, std::span<const DetailRule> rules, const DetailSettings& settings, u32 ticks) {
			const u64 before = _field.GetCounters().generations;
			for (u32 tick = 0; tick < ticks; ++tick) {
				_field.Tick({&view, 1}, rules, settings, nullptr);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return _field.GetCounters().generations - before;
		}

		DetailField& GetField() { return _field; }
		MeadowSource& GetSource() { return _source; }
	private:
		MeadowSource _source;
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

TEST(TerrainDetailBudgetTest, UnevenMeadowSettles) {
	const Workers workers;
	const DetailRule rules[] = {Grass(3)};
	for (const Vec3& eye : {Eye(700.3, 300.7), Eye(688.0, 304.0)}) {
		Meadow meadow(UnevenDensity);
		ASSERT_TRUE(meadow.Initialize());
		ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
		const u32 chunks = meadow.GetField().GetCounters().chunks;
		const size_t roomy = meadow.Held().size();
		for (const u32 percent : {90u, 75u, 50u, 33u, 20u, 7u}) {
			DetailSettings tight;
			tight.budget = chunks * percent / 100 * DETAIL_CHUNK;
			ASSERT_TRUE(meadow.Settle(eye, rules, tight)) << eye.x << " " << percent;
			EXPECT_GT(meadow.Held().size(), 0u) << eye.x << " " << percent;
			EXPECT_LT(meadow.Held().size(), roomy) << eye.x << " " << percent;
			EXPECT_EQ(meadow.CountFitting(), 0u) << eye.x << " " << percent;
			EXPECT_EQ(meadow.CountGenerations(eye, rules, tight, 10), 0u) << eye.x << " " << percent;
		}
	}
}

TEST(TerrainDetailBudgetTest, HugePatchEvictsNothing) {
	const Workers workers;
	Meadow meadow([](u16, i64, i64) { return u8{30}; });
	ASSERT_TRUE(meadow.Initialize());
	const DetailRule rules[] = {Grass(3)};
	const Vec3 eye = Eye(690.3, 300.7);
	DetailSettings tiny;
	tiny.budget = 10 * DETAIL_CHUNK;
	ASSERT_TRUE(meadow.Settle(eye, rules, tiny));
	const u64 huge = PackDetailPatch(PageKey{2, 1, 0}, 5, 1, 0);
	std::set<u64> held = meadow.Held();
	ASSERT_GT(held.size(), 1u);
	ASSERT_EQ(held.erase(huge), 1u);

	meadow.GetSource().Replace([](u16, i64 x, i64 z) { return x > 672 && x < 704 && z > 288 && z < 320 ? u8{255} : u8{30}; },
							   PageEdit{673, 289, 703, 319});
	const u64 dropped = meadow.GetField().GetCounters().dropped;
	meadow.GetField().Tick({&eye, 1}, rules, tiny, nullptr);
	EXPECT_GT(meadow.GetField().GetPatches().at(huge).needed, tiny.budget / DETAIL_CHUNK);
	EXPECT_EQ(meadow.GetField().GetCounters().dropped, dropped);
	EXPECT_EQ(meadow.Held(), held);
	ASSERT_TRUE(meadow.Settle(eye, rules, tiny));
	const std::set<u64> after = meadow.Held();
	EXPECT_TRUE(std::includes(after.begin(), after.end(), held.begin(), held.end()));
}

TEST(TerrainDetailBudgetTest, HeldPatchesIgnoreHistory) {
	const Workers workers;
	Meadow walked(UnevenDensity);
	ASSERT_TRUE(walked.Initialize());
	const DetailRule rules[] = {Grass(3)};
	ASSERT_TRUE(walked.Settle(Eye(700.3, 300.7), rules, DetailSettings{}));
	DetailSettings tight;
	tight.budget = walked.GetField().GetCounters().chunks * 45 / 100 * DETAIL_CHUNK;
	for (const f64 step : {0.0, 9.0, 31.0, 58.0, 120.0}) {
		ASSERT_TRUE(walked.Settle(Eye(700.3 + step, 300.7), rules, tight)) << step;
	}
	DetailRule thinned = Grass(3);
	for (const f32 density : {3.8f, 3.4f, 2.9f, 3.3f}) {
		thinned.density = density;
		const Vec3 eye = Eye(820.3, 300.7);
		ASSERT_TRUE(walked.Settle(eye, {&thinned, 1}, tight)) << density;

		Meadow fresh(UnevenDensity);
		ASSERT_TRUE(fresh.Initialize());
		ASSERT_TRUE(fresh.Settle(eye, {&thinned, 1}, tight)) << density;
		EXPECT_GT(fresh.Measure().rejected, 0u) << density;
		EXPECT_EQ(walked.Held(), fresh.Held()) << density;
	}
}

TEST(TerrainDetailBudgetTest, UnreadableDetailsSettle) {
	const Workers workers;
	Meadow meadow;
	ASSERT_TRUE(meadow.Initialize());
	const DetailRule rules[] = {Grass(3)};
	const Vec3 eye = Eye(700.0, 300.0);
	meadow.GetSource().SetFailing(true);
	ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
	EXPECT_EQ(meadow.GetField().GetCounters().instances, 0u);

	meadow.GetSource().SetFailing(false);
	meadow.GetSource().Replace(UnevenDensity);
	ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
	const u32 instances = meadow.GetField().GetCounters().instances;
	EXPECT_GT(instances, 0u);

	meadow.GetSource().SetFailing(true);
	meadow.GetSource().Replace(UnevenDensity);
	ASSERT_TRUE(meadow.Settle(eye, rules, DetailSettings{}));
	EXPECT_EQ(meadow.GetField().GetCounters().instances, instances);
}

TEST(TerrainDetailBudgetTest, RereadPagesRefitPatches) {
	const Workers workers;
	const DetailRule rules[] = {Grass(3)};
	const Vec3 eye = Eye(700.3, 300.7);
	Meadow edited(UnevenDensity);
	ASSERT_TRUE(edited.Initialize());
	ASSERT_TRUE(edited.Settle(eye, rules, DetailSettings{}));
	DetailSettings tight;
	tight.budget = edited.GetField().GetCounters().chunks * 45 / 100 * DETAIL_CHUNK;
	ASSERT_TRUE(edited.Settle(eye, rules, tight));
	for (const u32 percent : {95u, 85u, 72u, 82u}) {
		const auto thinned = [percent](u16 kind, i64 x, i64 z) { return static_cast<u8>(UnevenDensity(kind, x, z) * percent / 100); };
		edited.GetSource().FailOnThread(std::this_thread::get_id());
		edited.GetSource().Replace(thinned);
		edited.GetField().Tick({&eye, 1}, rules, tight, nullptr);
		edited.GetSource().FailOnThread({});
		ASSERT_TRUE(edited.Settle(eye, rules, tight)) << percent;

		Meadow fresh(thinned);
		ASSERT_TRUE(fresh.Initialize());
		ASSERT_TRUE(fresh.Settle(eye, rules, tight)) << percent;
		EXPECT_GT(fresh.Measure().rejected, 0u) << percent;
		EXPECT_EQ(edited.Held(), fresh.Held()) << percent;
	}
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
