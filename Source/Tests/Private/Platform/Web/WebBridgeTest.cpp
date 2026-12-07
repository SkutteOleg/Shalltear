#include "TestsPCH.h"

#include "Platform/Web/WebBridge.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace Shalltear;

extern "C" {
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
void ShalltearTestsPostLater(u32 kind, i32 first, i32 delayMs);
i32 ShalltearTestsPostMoves(u32 moveKind, u32 otherKind, i32 moves, i32 otherEvery);
i32 ShalltearTestsPending();
i32 ShalltearTestsCheckLayout(u32 version, u32 recordBytes, u32 capacity, char* buffer, i32 size);
}

namespace {

	Web::Record Make(Web::RecordKind kind, i32 first = 0) {
		Web::Record record;
		record.kind = kind;
		record.values[0] = first;
		return record;
	}

	u32 KindOf(Web::RecordKind kind) {
		return static_cast<u32>(kind);
	}

	std::vector<Web::Record> DrainAll(Web::Ring& ring) {
		std::vector<Web::Record> all;
		std::array<Web::Record, 64> batch;
		while (const size_t count = ring.Drain(batch)) {
			all.insert(all.end(), batch.begin(), batch.begin() + static_cast<std::ptrdiff_t>(count));
		}
		return all;
	}

	f64 SecondsSince(std::chrono::steady_clock::time_point start) {
		return std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
	}

	str CheckLayout(u32 version, u32 recordBytes, u32 capacity) {
		char buffer[512];
		const i32 length = ShalltearTestsCheckLayout(version, recordBytes, capacity, buffer, static_cast<i32>(sizeof(buffer)));
		return length > 0 ? str(buffer) : str();
	}

	class LifecycleLog : public Object {
	public:
		int suspending = 0;
		int resumed = 0;

		void Subscribe() {
			ApplicationEvents::Suspending.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(this), &LifecycleLog::OnSuspending);
			ApplicationEvents::Resumed.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(this), &LifecycleLog::OnResumed);
		}

		~LifecycleLog() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnSuspending(const ApplicationSuspendingEvent&) { ++suspending; }
		void OnResumed(const ApplicationResumedEvent&) { ++resumed; }
	};

	class WebLifecycleTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			ShalltearTestsPostRecord(KindOf(Web::RecordKind::Visibility), 1, 0);
			WindowSystem::PumpEvents();
			WindowSystem::Terminate();
		}
	};

} // namespace

TEST(WebBridgeTest, RecordsArriveInOrder) {
	auto ring = std::make_unique<Web::Ring>();
	ring->written = ring->read = 0xFFFFFFFEu;
	EXPECT_TRUE(ring->Post(Make(Web::RecordKind::Visibility, 0)));
	EXPECT_TRUE(ring->Post(Make(Web::RecordKind::Focus, 1)));
	Web::Record move = Make(Web::RecordKind::PointerMove, 3);
	move.axes[1] = 2.5f;
	move.time = 1234.5;
	EXPECT_TRUE(ring->Post(move));

	const std::vector<Web::Record> records = DrainAll(*ring);
	ASSERT_EQ(records.size(), 3u);
	EXPECT_EQ(records[0].kind, Web::RecordKind::Visibility);
	EXPECT_EQ(records[1].kind, Web::RecordKind::Focus);
	EXPECT_EQ(records[1].values[0], 1);
	EXPECT_EQ(records[2].kind, Web::RecordKind::PointerMove);
	EXPECT_EQ(records[2].values[0], 3);
	EXPECT_EQ(records[2].axes[1], 2.5f);
	EXPECT_EQ(records[2].time, 1234.5);
	EXPECT_EQ(ring->read.load(), 1u);
	EXPECT_TRUE(DrainAll(*ring).empty());

	for (u32 i = 0; i < Web::RING_CAPACITY; ++i) {
		ASSERT_TRUE(ring->Post(Make(Web::RecordKind::Focus, static_cast<i32>(i))));
	}
	EXPECT_FALSE(ring->Post(Make(Web::RecordKind::Focus)));
	EXPECT_EQ(DrainAll(*ring).size(), Web::RING_CAPACITY);
}

TEST(WebBridgeTest, WaitWakesOnPost) {
	auto ring = std::make_unique<Web::Ring>();
	EXPECT_FALSE(ring->Wait(0.0));
	std::atomic<bool> started{false};
	std::atomic<bool> woke{false};
	f64 waited = 0.0;
	bool pending = false;
	std::thread waiter([&] {
		const auto start = std::chrono::steady_clock::now();
		started = true;
		pending = ring->Wait(5.0);
		waited = SecondsSince(start);
		woke = true;
	});
	const auto spawned = std::chrono::steady_clock::now();
	while (!started.load() && SecondsSince(spawned) < 5.0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_FALSE(woke.load());
	ring->Post(Make(Web::RecordKind::Focus, 1));
	waiter.join();
	EXPECT_TRUE(pending);
	EXPECT_GE(waited, 0.15);
	EXPECT_LT(waited, 2.0);
}

TEST(WebBridgeTest, PageRecordWakesTheGameThread) {
	Web::Ring& ring = Web::GetRing();
	DrainAll(ring);
	ShalltearTestsPostLater(KindOf(Web::RecordKind::Focus), 7, 200);
	const auto start = std::chrono::steady_clock::now();
	bool arrived = false;
	while (!arrived && SecondsSince(start) < 5.0) {
		ring.Wait(5.0);
		for (const Web::Record& record : DrainAll(ring)) {
			arrived = arrived || (record.kind == Web::RecordKind::Focus && record.values[0] == 7);
		}
	}
	const f64 waited = SecondsSince(start);
	EXPECT_TRUE(arrived);
	EXPECT_GE(waited, 0.15);
	EXPECT_LT(waited, 2.0);
}

TEST(WebBridgeTest, FullRingDropsOnlyPointerMoves) {
	Web::Ring& ring = Web::GetRing();
	DrainAll(ring);
	const u32 droppedBefore = ring.dropped.load();
	constexpr i32 MOVES = 6000;
	constexpr i32 OTHER_EVERY = 50;
	const i32 others = ShalltearTestsPostMoves(KindOf(Web::RecordKind::PointerMove), KindOf(Web::RecordKind::Focus), MOVES, OTHER_EVERY);
	ASSERT_EQ(others, MOVES / OTHER_EVERY);
	EXPECT_GT(ShalltearTestsPending(), 0);

	std::vector<Web::Record> records;
	const auto start = std::chrono::steady_clock::now();
	for (;;) {
		const i32 pending = ShalltearTestsPending();
		const std::vector<Web::Record> batch = DrainAll(ring);
		records.insert(records.end(), batch.begin(), batch.end());
		if (batch.empty() && pending == 0) {
			break;
		}
		ASSERT_LT(SecondsSince(start), 10.0);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}

	std::vector<i32> moves;
	std::vector<i32> kept;
	f32 movement = 0.0f;
	for (const Web::Record& record : records) {
		if (record.kind == Web::RecordKind::PointerMove) {
			moves.push_back(record.values[0]);
			movement += record.axes[1];
		} else if (record.kind == Web::RecordKind::Focus) {
			kept.push_back(record.values[0]);
		}
	}
	ASSERT_EQ(kept.size(), static_cast<size_t>(others));
	for (i32 i = 0; i < others; ++i) {
		EXPECT_EQ(kept[static_cast<size_t>(i)], i);
	}
	ASSERT_FALSE(moves.empty());
	EXPECT_LT(moves.size(), static_cast<size_t>(MOVES));
	for (size_t i = 1; i < moves.size(); ++i) {
		EXPECT_LT(moves[i - 1], moves[i]);
	}
	EXPECT_EQ(moves.back(), MOVES - 1);
	EXPECT_EQ(movement, static_cast<f32>(MOVES));
	EXPECT_EQ(ring.dropped.load() - droppedBefore, static_cast<u32>(MOVES) - static_cast<u32>(moves.size()));
}

TEST(WebBridgeTest, UnknownLayoutVersionRefusesToStart) {
	EXPECT_EQ(CheckLayout(Web::RING_LAYOUT_VERSION, sizeof(Web::Record), Web::RING_CAPACITY), "");
	const str newer = CheckLayout(Web::RING_LAYOUT_VERSION + 1, sizeof(Web::Record), Web::RING_CAPACITY);
	EXPECT_NE(newer.find("event ring version " + std::to_string(Web::RING_LAYOUT_VERSION + 1)), str::npos) << newer;
	EXPECT_NE(newer.find("Reload the page"), str::npos) << newer;
	EXPECT_NE(CheckLayout(Web::RING_LAYOUT_VERSION, 48, Web::RING_CAPACITY), "");
	EXPECT_NE(CheckLayout(Web::RING_LAYOUT_VERSION, sizeof(Web::Record), 3000), "");
	EXPECT_NE(CheckLayout(Web::RING_LAYOUT_VERSION, sizeof(Web::Record), 0), "");
}

TEST_F(WebLifecycleTest, HiddenRecordSetsSuspended) {
	auto log = MakeShared<LifecycleLog>();
	log->Subscribe();
	const u32 visibility = KindOf(Web::RecordKind::Visibility);
	const i32 change = static_cast<i32>(Web::VisibilityCause::VisibilityChange);
	const i32 transition = static_cast<i32>(Web::VisibilityCause::PageTransition);

	ShalltearTestsPostRecord(visibility, 0, change);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->suspending, 1);
	ShalltearTestsPostRecord(visibility, 0, transition);
	WindowSystem::PumpEvents();
	EXPECT_EQ(log->suspending, 1);

	ShalltearTestsPostRecord(visibility, 1, change);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->resumed, 1);

	ShalltearTestsPostRecord(visibility, 0, transition);
	ShalltearTestsPostRecord(visibility, 1, transition);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->suspending, 2);
	EXPECT_EQ(log->resumed, 2);
}
