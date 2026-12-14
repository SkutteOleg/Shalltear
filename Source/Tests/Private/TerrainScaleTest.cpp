#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainModelView.h"

#include "Draw/Selection.h"
#include "Store/PageStore.h"

#include "Shalltear/Core/Jobs/JobSystem.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>
#include <vector>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr f32 FRAME = 1.0f / 60.0f;
	constexpr u32 LARGE_TILE_PAGES = 4;
	constexpr i32 LARGE_HALF = 8;
	constexpr u32 SMALL_TILE_PAGES = 1;
	constexpr i32 SMALL_HALF = 32;
	constexpr f64 WORLD_EDGE = 7500.0;
	constexpr u64 EMPTY = ~u64{0};

	StoreSettings Defaults() {
		StoreSettings settings;
		settings.fullDistance = 256.0f;
		settings.budget = 128;
		return settings;
	}

	StoreViewer Eye(f64 x, f64 z) {
		return StoreViewer{Vec3{static_cast<f32>(x), static_cast<f32>(ModelHeight(x, z) + 2.0), static_cast<f32>(z)}, 1.0f};
	}

	std::array<u32, MAX_PAGE_LEVELS> PerLevel(const PageStore& store) {
		Vector<PageKey> keys;
		store.GetResidentKeys(keys);
		std::array<u32, MAX_PAGE_LEVELS> levels{};
		for (const PageKey& key : keys) {
			++levels[key.level];
		}
		return levels;
	}

	u8 FinestUnder(const PageStore& store, f32 x, f32 z) {
		for (u32 level = 0; level <= store.GetTopLevel(); ++level) {
			const f32 size = store.GetPageSize(level);
			if (store.FindResident(PageKey{PageCoordOf(x, size), PageCoordOf(z, size), static_cast<u8>(level)})) {
				return static_cast<u8>(level);
			}
		}
		return 255;
	}

	class ScopedJobs {
	public:
		ScopedJobs() : _owns(JobSystem::GetWorkerCount() == 0) {
			if (_owns) {
				JobSystem::Initialize();
			}
		}
		~ScopedJobs() {
			if (_owns) {
				JobSystem::Terminate();
			}
		}
	private:
		bool _owns = false;
	};

	class SlotSink : public IPageSink {
	public:
		void OnUpload(u32 slot, const PageData& page) override {
			if (slot >= _keys.size()) {
				_keys.resize(slot + 1, EMPTY);
			}
			const u64 key = PackPageKey(page.key);
			overwrites += _keys[slot] != EMPTY && _keys[slot] != key ? 1u : 0u;
			_keys[slot] = key;
		}
		void OnEvict(u32 slot, PageKey key) override {
			mismatched += slot >= _keys.size() || _keys[slot] != PackPageKey(key) ? 1u : 0u;
			if (slot < _keys.size()) {
				_keys[slot] = EMPTY;
			}
		}
		u64 KeyIn(u32 slot) const { return slot < _keys.size() ? _keys[slot] : EMPTY; }
		u32 Occupied() const { return static_cast<u32>(_keys.size() - static_cast<size_t>(std::count(_keys.begin(), _keys.end(), EMPTY))); }

		u64 overwrites = 0;
		u64 mismatched = 0;
	private:
		std::vector<u64> _keys;
	};

#if defined(SHALLTEAR_CONFIG_RELEASE)
	template <typename Work>
	f64 MedianMicroseconds(u32 runs, Work&& work) {
		std::vector<f64> times;
		times.reserve(runs);
		for (u32 run = 0; run < runs; ++run) {
			const auto start = std::chrono::steady_clock::now();
			work();
			times.push_back(std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - start).count());
		}
		std::sort(times.begin(), times.end());
		return times[times.size() / 2];
	}
#endif

} // anonymous namespace

TEST(TerrainScaleTest, CostIgnoresTheTileCount) {
	FunctionSource largeTiles(ModelGrid(LARGE_TILE_PAGES), LARGE_HALF, Shape::Model, NodeForm::Model);
	FunctionSource smallTiles(ModelGrid(SMALL_TILE_PAGES), SMALL_HALF, Shape::Model, NodeForm::Model);
	ASSERT_EQ(largeTiles.GetTiles().size(), 256u);
	ASSERT_EQ(smallTiles.GetTiles().size(), 4096u);
	PageStore few(largeTiles, Defaults());
	PageStore many(smallTiles, Defaults());
	ASSERT_TRUE(few.Initialize());
	ASSERT_TRUE(many.Initialize());
	ASSERT_EQ(many.GetTopLevel(), few.GetTopLevel());
	ASSERT_EQ(many.GetPageCount(), few.GetPageCount());
	const StoreViewer viewer{ModelEye(), 1.0f};
	few.Finish({&viewer, 1});
	many.Finish({&viewer, 1});

	EXPECT_EQ(PerLevel(many), PerLevel(few));
	EXPECT_EQ(many.GetSlotsInUse(), few.GetSlotsInUse());
	EXPECT_EQ(many.GetCounters().resident, 49u);

	PatchSelector fewSelector;
	PatchSelector manySelector;
	const SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	EXPECT_EQ(manySelector.Select(many, view), fewSelector.Select(few, view));
	EXPECT_EQ(manySelector.GetVisited(), fewSelector.GetVisited());

#if defined(SHALLTEAR_CONFIG_RELEASE)
	f64 fewTick = 0.0;
	f64 manyTick = 0.0;
	f64 fewSelect = 0.0;
	f64 manySelect = 0.0;
	for (u32 round = 0; round < 3; ++round) {
		fewTick += MedianMicroseconds(201, [&]() { few.Tick({&viewer, 1}, FRAME); });
		manyTick += MedianMicroseconds(201, [&]() { many.Tick({&viewer, 1}, FRAME); });
		fewSelect += MedianMicroseconds(201, [&]() { fewSelector.Select(few, view); });
		manySelect += MedianMicroseconds(201, [&]() { manySelector.Select(many, view); });
	}
	EXPECT_LT(manyTick, 1.25 * fewTick + 3.0) << fewTick / 3.0 << " us -> " << manyTick / 3.0;
	EXPECT_LT(manySelect, 1.25 * fewSelect + 3.0) << fewSelect / 3.0 << " us -> " << manySelect / 3.0;
#endif
}

TEST(TerrainScaleTest, FlightNeverDrawsAnUnusablePage) {
	ScopedJobs jobs;
	FunctionSource source(ModelGrid(SMALL_TILE_PAGES), SMALL_HALF, Shape::Model, NodeForm::Model);
	PageStore store(source, Defaults());
	SlotSink sink;
	store.SetSink(&sink);
	ASSERT_TRUE(store.Initialize());
	PatchSelector selector;
	u32 frames = 0;
	u32 behind = 0;
	for (const f32 speed : {10.0f, 60.0f, 600.0f}) {
		constexpr f64 START_X = -WORLD_EDGE;
		constexpr f64 START_Z = MODEL_EYE_Z;
		StoreViewer viewer = Eye(START_X, START_Z);
		store.Finish({&viewer, 1});
		for (u32 frame = 0; frame < 900; ++frame) {
			viewer = Eye(START_X + static_cast<f64>(speed) * frame * FRAME, START_Z);
			store.Tick({&viewer, 1}, FRAME);
			selector.Select(store, ModelView(viewer.position, Vec3(1.0f, -0.2f, 0.0f).Normalized()));
			ASSERT_GT(selector.GetPatches().size(), 0u) << speed << " m/s, frame " << frame;
			for (const SelectedPatch& patch : selector.GetPatches()) {
				const ResidentPage page = store.FindResidentPage(patch.page);
				ASSERT_NE(page.data, nullptr) << speed << " m/s, frame " << frame;
				ASSERT_EQ(page.slot, patch.slot) << speed << " m/s, frame " << frame;
				ASSERT_EQ(sink.KeyIn(patch.slot), PackPageKey(patch.page)) << speed << " m/s, frame " << frame;
			}
			behind += FinestUnder(store, viewer.position.x, viewer.position.z) > 0 ? 1u : 0u;
			++frames;
		}
	}
	EXPECT_EQ(sink.overwrites, 0u);
	EXPECT_EQ(sink.mismatched, 0u);
	EXPECT_GT(behind, 0u);
	EXPECT_LT(behind, frames);
}

TEST(TerrainScaleTest, JumpRefinesFromCoarseToFine) {
	ScopedJobs jobs;
	FunctionSource source(ModelGrid(SMALL_TILE_PAGES), SMALL_HALF, Shape::Model, NodeForm::Model);
	StoreSettings settings = Defaults();
	settings.readsInFlight = 64;
	settings.uploadsPerFrame = 8;
	PageStore store(source, settings);
	ASSERT_TRUE(store.Initialize());
	StoreViewer viewer = Eye(-WORLD_EDGE, -WORLD_EDGE);
	store.Finish({&viewer, 1});
	const size_t before = source.GetReadCount();

	constexpr f64 LANDING = 20000.0 / 1.4142135623730951 - WORLD_EDGE;
	viewer = Eye(LANDING, LANDING);
	const f32 x = viewer.position.x;
	const f32 z = viewer.position.z;
	std::vector<u8> finest;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	do {
		store.Tick({&viewer, 1}, FRAME);
		finest.push_back(FinestUnder(store, x, z));
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	} while (finest.back() != 0 && std::chrono::steady_clock::now() < deadline);

	ASSERT_EQ(finest.back(), 0u);
	EXPECT_EQ(finest.front(), store.GetTopLevel());
	for (size_t at = 1; at < finest.size(); ++at) {
		ASSERT_LE(finest[at], finest[at - 1]) << "frame " << at;
		ASSERT_LE(finest[at - 1] - finest[at], 1) << "frame " << at;
	}
	std::vector<u8> under;
	const std::vector<PageKey> log = source.GetLog();
	for (size_t at = before; at < log.size(); ++at) {
		const f32 size = store.GetPageSize(log[at].level);
		if (log[at].x == PageCoordOf(x, size) && log[at].z == PageCoordOf(z, size)) {
			under.push_back(log[at].level);
		}
	}
	ASSERT_EQ(under.size(), store.GetTopLevel());
	for (size_t at = 0; at < under.size(); ++at) {
		EXPECT_EQ(under[at], store.GetTopLevel() - 1 - at) << "read " << at;
	}
}

TEST(TerrainScaleTest, LongRunReturnsEachSlot) {
	ScopedJobs jobs;
	FunctionSource source(ModelGrid(SMALL_TILE_PAGES), SMALL_HALF, Shape::Model, NodeForm::Model);
	source.SetNormals(false, 0.0);
	PageStore store(source, Defaults());
	SlotSink sink;
	store.SetSink(&sink);
	ASSERT_TRUE(store.Initialize());
	const StoreViewer start = Eye(MODEL_EYE_X, MODEL_EYE_Z);
	store.Finish({&start, 1});
	const u32 resident = store.GetCounters().resident;
	ASSERT_EQ(sink.Occupied(), resident);
	Vector<PageKey> startKeys;
	store.GetResidentKeys(startKeys);

	std::mt19937 random(20261211);
	std::uniform_real_distribution<f64> turn(-0.3, 0.3);
	std::uniform_real_distribution<f64> step(0.0, 40.0);
	std::uniform_int_distribution<u32> jump(0, 499);
	f64 x = MODEL_EYE_X;
	f64 z = MODEL_EYE_Z;
	f64 heading = 0.0;
	for (u32 tick = 0; tick < 10000; ++tick) {
		heading += turn(random);
		const f64 length = jump(random) == 0 ? 10000.0 : step(random);
		x = std::clamp(x + std::cos(heading) * length, -WORLD_EDGE, WORLD_EDGE);
		z = std::clamp(z + std::sin(heading) * length, -WORLD_EDGE, WORLD_EDGE);
		const StoreViewer viewer = Eye(x, z);
		store.Tick({&viewer, 1}, FRAME);
		ASSERT_LE(store.GetSlotsInUse(), store.GetSlotCapacity()) << "tick " << tick;
	}
	ASSERT_TRUE(store.Finish({&start, 1}, 30.0));

	const u32 after = store.GetCounters().resident;
	EXPECT_EQ(store.GetSlotsInUse(), after);
	EXPECT_EQ(sink.Occupied(), after);
	EXPECT_GE(after, resident);
	EXPECT_LE(after, resident + 4);
	EXPECT_EQ(sink.overwrites, 0u);
	EXPECT_EQ(sink.mismatched, 0u);
	for (const PageKey& key : startKeys) {
		EXPECT_NE(store.FindResident(key), nullptr) << key.x << ", " << key.z << " of level " << u32{key.level};
	}
	Vector<PageKey> keys;
	store.GetResidentKeys(keys);
	for (const PageKey& key : keys) {
		u32 slot = 0;
		ASSERT_TRUE(store.GetSlot(key, slot));
		EXPECT_EQ(sink.KeyIn(slot), PackPageKey(key));
	}
}

#endif
