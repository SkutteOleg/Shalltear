#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"
#include "ThreadAllocationWatch.h"

#include "Store/PageStore.h"
#include "TerrainRuntime.h"

#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <thread>
#include <vector>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr i32 HALF_TILES = 8;
	constexpr f64 EYE_X = 700.0;
	constexpr f64 EYE_Z = 300.0;
	constexpr f32 FRAME = 1.0f / 60.0f;

	StoreSettings Defaults(f32 fullDistance = 256.0f, u32 budget = 128) {
		StoreSettings settings;
		settings.fullDistance = fullDistance;
		settings.budget = budget;
		return settings;
	}

	StoreViewer Eye(f64 x, f64 z) {
		return StoreViewer{Vec3{static_cast<f32>(x), static_cast<f32>(ModelHeight(x, z) + 2.0), static_cast<f32>(z)}, 1.0f};
	}

	PageKey Parent(PageKey key) {
		return PageKey{key.x >> 1, key.z >> 1, static_cast<u8>(key.level + 1)};
	}

	std::set<u64> ResidentSet(const PageStore& store) {
		Vector<PageKey> keys;
		store.GetResidentKeys(keys);
		std::set<u64> out;
		for (const PageKey& key : keys) {
			out.insert(PackPageKey(key));
		}
		return out;
	}

	std::array<u32, MAX_PAGE_LEVELS> PerLevel(const PageStore& store) {
		std::array<u32, MAX_PAGE_LEVELS> levels{};
		for (u64 packed : ResidentSet(store)) {
			++levels[UnpackPageKey(packed).level];
		}
		return levels;
	}

	class ModelDistances {
	public:
		explicit ModelDistances(const TerrainGrid& grid) : _grid(grid) {}

		f32 Get(PageKey key, const Vec3& eye) {
			auto found = _bounds.find(PackPageKey(key));
			if (found == _bounds.end()) {
				PageData data;
				FillModelPage(_grid, key, data);
				found = _bounds.emplace(PackPageKey(key), data.nodes[0]).first;
			}
			const PageNode& node = found->second;
			const f32 size = static_cast<f32>(PAGE_CELLS) * _grid.spacing * static_cast<f32>(1u << key.level);
			const f32 x0 = static_cast<f32>(key.x) * size;
			const f32 z0 = static_cast<f32>(key.z) * size;
			const f32 low = _grid.heightBase + static_cast<f32>(node.lowest) * _grid.heightStep;
			const f32 high = _grid.heightBase + static_cast<f32>(node.highest) * _grid.heightStep;
			const f32 dx = std::max({x0 - eye.x, eye.x - (x0 + size), 0.0f});
			const f32 dy = std::max({low - eye.y, eye.y - high, 0.0f});
			const f32 dz = std::max({z0 - eye.z, eye.z - (z0 + size), 0.0f});
			return std::sqrt(dx * dx + dy * dy + dz * dz);
		}
	private:
		TerrainGrid _grid;
		std::map<u64, PageNode> _bounds;
	};

	size_t ReadsOf(const FunctionSource& source, PageKey key) {
		size_t count = 0;
		for (const PageKey& read : source.GetLog()) {
			count += read.x == key.x && read.z == key.z && read.level == key.level ? 1u : 0u;
		}
		return count;
	}

	class CountingSink : public IPageSink {
	public:
		void OnUpload(u32 slot, const PageData& page) override {
			++uploads;
			highestSlot = std::max(highestSlot, slot);
			allFull = allFull && page.heights.size() == PAGE_SAMPLE_COUNT;
		}
		void OnEvict(u32 slot, PageKey key) override {
			(void)slot;
			(void)key;
			++evictions;
		}

		u64 uploads = 0;
		u64 evictions = 0;
		u32 highestSlot = 0;
		bool allFull = true;
	};

	class TextureSink : public IPageSink {
	public:
		void OnUpload(u32 slot, const PageData& page) override {
			if (slot >= _bare.size()) {
				_bare.resize(slot + 1, 0);
			}
			_bare[slot] = page.normals.empty() ? 1 : 0;
			bareUploads += page.normals.empty() ? 1u : 0u;
		}
		void OnEvict(u32 slot, PageKey key) override {
			(void)key;
			if (slot < _bare.size()) {
				_bare[slot] = 0;
			}
		}
		u32 Bare() const { return static_cast<u32>(std::count(_bare.begin(), _bare.end(), u8{1})); }

		u32 bareUploads = 0;
	private:
		std::vector<u8> _bare;
	};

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

} // anonymous namespace

TEST(TerrainStoreTest, RingsWantEachLevel) {
	FunctionSource source(ModelGrid(), HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	EXPECT_EQ(store.GetTopLevel(), 5u);
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	store.Finish({&eye, 1});

	const std::array<u32, MAX_PAGE_LEVELS> levels = PerLevel(store);
	const u32 expected[] = {8, 9, 9, 9, 10, 4};
	for (u32 level = 0; level < 6; ++level) {
		EXPECT_EQ(levels[level], expected[level]) << "level " << level;
	}
	EXPECT_EQ(store.GetCounters().resident, 49u);

	for (const auto& [distance, total] : {std::pair{128.0f, 23u}, std::pair{512.0f, 120u}}) {
		FunctionSource other(ModelGrid(), HALF_TILES);
		PageStore sized(other, Defaults(distance));
		ASSERT_TRUE(sized.Initialize());
		sized.Finish({&eye, 1});
		EXPECT_EQ(sized.GetCounters().resident, total) << distance << " m";
	}
}

TEST(TerrainStoreTest, TopLevelIsAlwaysWanted) {
	FunctionSource source(ModelGrid(), HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	EXPECT_EQ(store.GetCounters().resident, 4u);

	store.Finish({});
	EXPECT_EQ(store.GetCounters().resident, 4u);

	const StoreViewer away{Vec3{100000.0f, 0.0f, 100000.0f}, 1.0f};
	store.Finish({&away, 1});
	EXPECT_EQ(PerLevel(store)[5], 4u);
	EXPECT_EQ(store.GetCounters().resident, 4u);

	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	store.Finish({&eye, 1});
	EXPECT_EQ(store.GetCounters().resident, 49u);
	store.Finish({&away, 1});
	EXPECT_EQ(store.GetCounters().resident, 4u);
	EXPECT_EQ(PerLevel(store)[5], 4u);
}

TEST(TerrainStoreTest, ParentArrivesBeforeItsChildIsUsable) {
	FunctionSource source(ModelGrid(), HALF_TILES);
	StoreSettings settings = Defaults();
	settings.readsInFlight = 64;
	settings.uploadsPerFrame = 1;
	PageStore store(source, settings);
	ASSERT_TRUE(store.Initialize());
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	const u32 top = store.GetTopLevel();

	std::set<u64> before = ResidentSet(store);
	size_t logged = source.GetReadCount();
	for (u32 tick = 0; tick < 600; ++tick) {
		store.Tick({&eye, 1}, FRAME);
		const std::vector<PageKey> log = source.GetLog();
		for (size_t at = logged; at < log.size(); ++at) {
			if (log[at].level < top) {
				EXPECT_TRUE(before.contains(PackPageKey(Parent(log[at])))) << "page " << log[at].x << ", " << log[at].z << " of level " << u32{log[at].level};
			}
		}
		logged = log.size();
		before = ResidentSet(store);
		for (u64 packed : before) {
			const PageKey key = UnpackPageKey(packed);
			if (key.level < top) {
				EXPECT_TRUE(before.contains(PackPageKey(Parent(key))));
			}
		}
		if (store.GetCounters().resident == 49 && store.GetCounters().reading == 0) {
			break;
		}
	}
	EXPECT_EQ(store.GetCounters().resident, 49u);
}

TEST(TerrainStoreTest, OrderIsCoarseThenNear) {
	const TerrainGrid grid = ModelGrid();
	FunctionSource source(grid, HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	ModelDistances distances(grid);

	Vector<PageKey> wanted;
	u32 checked = 0;
	for (u32 tick = 0; tick < 600; ++tick) {
		store.Tick({&eye, 1}, FRAME);
		store.GetWantedKeys(wanted);
		for (size_t at = 1; at < wanted.size(); ++at) {
			const PageKey a = wanted[at - 1];
			const PageKey b = wanted[at];
			EXPECT_GE(a.level, b.level);
			if (a.level == b.level) {
				EXPECT_LE(distances.Get(a, eye.position), distances.Get(b, eye.position) + 1e-3f);
			}
			++checked;
		}
		if (store.GetCounters().resident == 49 && store.GetCounters().reading == 0) {
			break;
		}
	}
	EXPECT_GT(checked, 48u);
}

TEST(TerrainStoreTest, BudgetLeavesOutFinestFarthest) {
	const TerrainGrid grid = ModelGrid();
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	ModelDistances distances(grid);

	FunctionSource full(grid, HALF_TILES);
	PageStore unbounded(full, Defaults());
	ASSERT_TRUE(unbounded.Initialize());
	unbounded.Finish({&eye, 1});
	std::vector<std::pair<f32, u64>> third;
	for (u64 packed : ResidentSet(unbounded)) {
		const PageKey key = UnpackPageKey(packed);
		if (key.level == 3) {
			third.emplace_back(distances.Get(key, eye.position), packed);
		}
	}
	std::sort(third.begin(), third.end());
	ASSERT_EQ(third.size(), 9u);

	for (u32 kept = 1; kept < 9; kept += 2) {
		FunctionSource source(grid, HALF_TILES);
		PageStore store(source, Defaults(256.0f, 14 + kept));
		ASSERT_TRUE(store.Initialize());
		store.Finish({&eye, 1});
		const std::array<u32, MAX_PAGE_LEVELS> levels = PerLevel(store);
		EXPECT_EQ(store.GetCounters().resident, 14 + kept);
		EXPECT_EQ(levels[5], 4u);
		EXPECT_EQ(levels[4], 10u);
		EXPECT_EQ(levels[3], kept);
		EXPECT_EQ(levels[2] + levels[1] + levels[0], 0u);
		const std::set<u64> resident = ResidentSet(store);
		for (size_t at = 0; at < third.size(); ++at) {
			EXPECT_EQ(resident.contains(third[at].second), at < kept) << "budget " << 14 + kept << ", nearest " << at;
		}
	}
}

TEST(TerrainStoreTest, EdgeOfARingDoesNotFlicker) {
	const TerrainGrid grid = ModelGrid();
	FunctionSource source(grid, HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());

	const PageKey page{0, 0, 0};
	PageData data;
	FillModelPage(grid, page, data);
	const f32 middle = grid.heightBase + (static_cast<f32>(data.nodes[0].lowest) + static_cast<f32>(data.nodes[0].highest)) * 0.5f * grid.heightStep;
	auto at = [&](f32 gap) { return StoreViewer{Vec3{256.0f + gap, middle, 128.0f}, 1.0f}; };

	StoreViewer viewer = at(280.0f);
	store.Finish({&viewer, 1});
	ASSERT_NE(store.FindResident(page), nullptr);
	EXPECT_EQ(ReadsOf(source, page), 1u);

	for (u32 round = 0; round < 20; ++round) {
		viewer = at(round % 2 == 0 ? 295.0f : 284.0f);
		for (u32 tick = 0; tick < 5; ++tick) {
			store.Tick({&viewer, 1}, FRAME);
			EXPECT_NE(store.FindResident(page), nullptr);
		}
	}
	EXPECT_EQ(ReadsOf(source, page), 1u);

	viewer = at(330.0f);
	store.Finish({&viewer, 1});
	EXPECT_EQ(store.FindResident(page), nullptr);
	viewer = at(300.0f);
	store.Finish({&viewer, 1});
	EXPECT_EQ(store.FindResident(page), nullptr);
	EXPECT_EQ(ReadsOf(source, page), 1u);
	viewer = at(280.0f);
	store.Finish({&viewer, 1});
	EXPECT_NE(store.FindResident(page), nullptr);
	EXPECT_EQ(ReadsOf(source, page), 2u);
}

TEST(TerrainStoreTest, TwoViewersShareAPage) {
	const TerrainGrid grid = ModelGrid();
	const StoreViewer viewers[2] = {Eye(EYE_X, EYE_Z), Eye(EYE_X + 200.0, EYE_Z)};

	std::set<u64> alone[2];
	for (u32 index = 0; index < 2; ++index) {
		FunctionSource source(grid, HALF_TILES);
		PageStore store(source, Defaults());
		ASSERT_TRUE(store.Initialize());
		store.Finish({&viewers[index], 1});
		alone[index] = ResidentSet(store);
	}
	std::set<u64> both = alone[0];
	both.insert(alone[1].begin(), alone[1].end());

	FunctionSource source(grid, HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	store.Finish({viewers, 2});
	EXPECT_EQ(ResidentSet(store), both);
	EXPECT_EQ(source.GetReadCount(), both.size());
	EXPECT_LT(both.size(), alone[0].size() + alone[1].size());
}

TEST(TerrainStoreTest, ArrivalRunsFromZeroToOne) {
	FunctionSource source(ModelGrid(), HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	Vector<PageKey> top;
	store.GetResidentKeys(top);
	for (const PageKey& key : top) {
		EXPECT_EQ(store.GetArrival(key), 1.0f);
	}

	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	std::set<u64> before = ResidentSet(store);
	u64 fresh = 0;
	for (u32 tick = 0; tick < 60 && fresh == 0; ++tick) {
		store.Tick({&eye, 1}, 0.05f);
		for (u64 packed : ResidentSet(store)) {
			fresh = fresh == 0 && !before.contains(packed) ? packed : fresh;
		}
	}
	ASSERT_NE(fresh, 0u);
	const PageKey key = UnpackPageKey(fresh);
	EXPECT_EQ(store.GetArrival(key), 0.0f);
	for (u32 step = 1; step <= 4; ++step) {
		store.Tick({&eye, 1}, 0.05f);
		EXPECT_NEAR(store.GetArrival(key), 0.2f * static_cast<f32>(step), 1e-5f);
	}
	store.Tick({&eye, 1}, 0.05f);
	store.Tick({&eye, 1}, 0.05f);
	EXPECT_EQ(store.GetArrival(key), 1.0f);

	store.Finish({&eye, 1});
	Vector<PageKey> resident;
	store.GetResidentKeys(resident);
	for (const PageKey& page : resident) {
		EXPECT_EQ(store.GetArrival(page), 1.0f);
	}
}

TEST(TerrainStoreTest, FailedReadWaitsForAChange) {
	FunctionSource source(ModelGrid(), HALF_TILES);
	source.FailTile(0, 0);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	store.Finish({&eye, 1});

	const PageKey tileTop{0, 0, 2};
	const PageKey under{2, 1, 0};
	EXPECT_EQ(ReadsOf(source, tileTop), 1u);
	EXPECT_EQ(store.GetCounters().readsFailed, 1u);
	EXPECT_EQ(store.FindResident(tileTop), nullptr);
	EXPECT_EQ(store.FindResident(under), nullptr);
	const size_t reads = source.GetReadCount();
	for (u32 tick = 0; tick < 120; ++tick) {
		store.Tick({&eye, 1}, FRAME);
	}
	EXPECT_EQ(source.GetReadCount(), reads);
	EXPECT_EQ(store.GetCounters().readsFailed, 1u);

	source.HealTiles();
	store.Finish({&eye, 1});
	EXPECT_EQ(ReadsOf(source, tileTop), 2u);
	EXPECT_NE(store.FindResident(tileTop), nullptr);
	EXPECT_NE(store.FindResident(under), nullptr);
	EXPECT_EQ(store.GetCounters().resident, 49u);
}

TEST(TerrainStoreTest, WalkReadsAsTheModel) {
	ScopedJobs jobs;
	FunctionSource source(ModelGrid(), HALF_TILES);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	StoreViewer viewer = Eye(EYE_X, EYE_Z);
	store.Finish({&viewer, 1});
	const u64 before = store.GetCounters().readsStarted;
	for (u32 second = 1; second <= 120; ++second) {
		viewer = Eye(EYE_X + 10.0 * second, EYE_Z);
		store.Finish({&viewer, 1});
	}
	const u64 reads = store.GetCounters().readsStarted - before;
	EXPECT_GE(reads, 25u);
	EXPECT_LE(reads, 29u);
}

TEST(TerrainStoreTest, SteadyFrameAllocatesNothing) {
	const StoreViewer viewers[2] = {Eye(EYE_X, EYE_Z), StoreViewer{Eye(EYE_X, EYE_Z).position + Vec3{0.0f, 30.0f, 0.0f}, 1.0f}};
	TerrainRuntime runtime(New<FunctionSource>(MemTag::Scene, ModelGrid(), HALF_TILES), Defaults());
	ASSERT_TRUE(runtime.Initialize());
	runtime.GetStore().Finish({viewers, 2});
	const StoreCounters settled = runtime.GetStore().GetCounters();
	ASSERT_GE(settled.resident, 49u);

	ThreadAllocationWatch::Watch(std::this_thread::get_id());
	for (u32 tick = 0; tick < 120; ++tick) {
		runtime.AddViewer(viewers[0]);
		runtime.NoteView(viewers[1].position);
		runtime.Tick(FRAME);
	}
	ThreadAllocationWatch::Stop();
	EXPECT_EQ(ThreadAllocationWatch::GetCount(), 0u);
	EXPECT_EQ(runtime.GetStore().GetCounters().readsStarted, settled.readsStarted);
	EXPECT_EQ(runtime.GetStore().GetCounters().resident, settled.resident);
}

TEST(TerrainStoreTest, RunsWithNoDevice) {
	ASSERT_EQ(RenderSystem::GetDevice(), nullptr);
	FunctionSource source(ModelGrid(), HALF_TILES);
	PageStore store(source, Defaults());
	CountingSink sink;
	store.SetSink(&sink);
	ASSERT_TRUE(store.Initialize());
	EXPECT_EQ(sink.uploads, 4u);

	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	store.Finish({&eye, 1});
	EXPECT_EQ(sink.uploads, store.GetCounters().uploads);
	EXPECT_EQ(store.GetCounters().resident, 49u);
	EXPECT_LT(sink.highestSlot, 49u);
	EXPECT_TRUE(sink.allFull);

	const StoreViewer away{Vec3{100000.0f, 0.0f, 100000.0f}, 1.0f};
	store.Finish({&away, 1});
	EXPECT_EQ(sink.evictions, 45u);
	EXPECT_EQ(sink.evictions, store.GetCounters().dropped);

	const PageData* top = store.FindResident(PageKey{0, 0, 5});
	ASSERT_NE(top, nullptr);
	EXPECT_EQ(top->heights.size(), PAGE_SAMPLE_COUNT);
	EXPECT_TRUE(top->surface.empty());
}

TEST(TerrainStoreTest, BarePageAsksForItsTextures) {
	ScopedJobs jobs;
	FunctionSource source(ModelGrid(), HALF_TILES);
	source.WantTextures(false);
	PageStore store(source, Defaults());
	ASSERT_TRUE(store.Initialize());
	TextureSink sink;
	store.SetSink(&sink);
	source.StallLevelZero(true);
	const StoreViewer eye = Eye(EYE_X, EYE_Z);
	const auto readingLevelZero = [&source]() {
		for (const PageKey& key : source.GetLog()) {
			if (key.level == 0) {
				return true;
			}
		}
		return false;
	};
	for (u32 tick = 0; tick < 2000 && !readingLevelZero(); ++tick) {
		store.Tick({&eye, 1}, FRAME);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	ASSERT_TRUE(readingLevelZero());
	source.WantTextures(true);
	store.RequestTextures();
	source.StallLevelZero(false);
	store.Finish({&eye, 1});
	EXPECT_GT(sink.bareUploads, 0u);
	EXPECT_GT(store.GetCounters().refreshes, 0u);
	EXPECT_EQ(sink.Bare(), 0u);
}

#endif
