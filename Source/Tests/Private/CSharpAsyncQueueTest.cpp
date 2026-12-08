#include "TestsPCH.h"

#include "AsyncCallbackQueue.h"

#include <stdexcept>
#include <thread>
#include <vector>

using Shalltear::i64;
using Shalltear::u32;
using Shalltear::CSharpImpl::AsyncCallbackQueue;

namespace {

	struct Trace {
		std::vector<int> values;
	};

	struct StepState {
		Trace* trace = nullptr;
		int value = 0;
	};

	void RecordValue(void* arg) {
		auto* state = static_cast<StepState*>(arg);
		state->trace->values.push_back(state->value);
	}

	struct ChainState {
		AsyncCallbackQueue* queue = nullptr;
		i64* now = nullptr;
		u32 count = 0;
		u32 limit = 0;
		bool nextFrameOnly = false;
	};

	void ChainCallback(void* arg) {
		auto* state = static_cast<ChainState*>(arg);
		++state->count;
		*state->now += 100;
		if (state->count < state->limit) {
			state->queue->Enqueue(&ChainCallback, state, *state->now, state->nextFrameOnly);
		}
	}

	struct ClearState {
		AsyncCallbackQueue* queue = nullptr;
		Trace* trace = nullptr;
		int value = 0;
	};

	void ClearInCallback(void* arg) {
		auto* state = static_cast<ClearState*>(arg);
		state->trace->values.push_back(state->value);
		state->queue->Clear();
	}

	struct ReenterState {
		AsyncCallbackQueue* queue = nullptr;
		i64 now = 0;
		u32 calls = 0;
	};

	void ReenterDrain(void* arg) {
		auto* state = static_cast<ReenterState*>(arg);
		++state->calls;
		state->queue->DrainDue([state] { return state->now; });
	}

	void ThrowCallback(void*) {
		throw std::runtime_error("callback failed");
	}

	struct CustomInvokeRecord {
		AsyncCallbackQueue::CallbackFn func = nullptr;
		void* arg = nullptr;
	};

	std::vector<CustomInvokeRecord>* _customRecords = nullptr;

	void CaptureInvoke(AsyncCallbackQueue::CallbackFn func, void* arg) {
		_customRecords->push_back(CustomInvokeRecord{func, arg});
		func(arg);
	}

} // anonymous namespace

TEST(CSharpAsyncQueueTest, RunsDueCallbacksInDueThenInsertionOrder) {
	AsyncCallbackQueue queue;
	Trace trace;
	StepState late{&trace, 1};
	StepState firstZero{&trace, 2};
	StepState secondZero{&trace, 3};
	StepState middle{&trace, 4};

	queue.Enqueue(nullptr, &late, 0);
	EXPECT_TRUE(queue.IsEmpty());

	queue.Enqueue(&RecordValue, &late, 200);
	queue.Enqueue(&RecordValue, &firstZero, 0);
	queue.Enqueue(&RecordValue, &secondZero, 0);
	queue.Enqueue(&RecordValue, &middle, 50);

	queue.DrainDue([] { return i64{100}; });
	EXPECT_EQ(trace.values, (std::vector<int>{2, 3, 4}));
	EXPECT_FALSE(queue.IsEmpty());

	queue.DrainDue([] { return i64{199}; });
	EXPECT_EQ(trace.values, (std::vector<int>{2, 3, 4}));

	queue.DrainDue([] { return i64{200}; });
	EXPECT_EQ(trace.values, (std::vector<int>{2, 3, 4, 1}));
	EXPECT_TRUE(queue.IsEmpty());
}

TEST(CSharpAsyncQueueTest, ChainedZeroDelayRunsSamePumpAndInfiniteChainIsBounded) {
	AsyncCallbackQueue queue;
	i64 now = 1000;
	ChainState state{&queue, &now, 0, 10, false};

	queue.Enqueue(&ChainCallback, &state, now);
	queue.DrainDue([&] { return now; });
	EXPECT_EQ(state.count, AsyncCallbackQueue::MAX_PASSES_PER_PUMP);
	EXPECT_FALSE(queue.IsEmpty());

	queue.DrainDue([&] { return now; });
	EXPECT_EQ(state.count, AsyncCallbackQueue::MAX_PASSES_PER_PUMP * 2);
}

TEST(CSharpAsyncQueueTest, NextFrameOnlyWaitsForNextPump) {
	AsyncCallbackQueue queue;
	i64 now = 500;
	ChainState state{&queue, &now, 0, 3, true};

	queue.Enqueue(&ChainCallback, &state, now, true);
	queue.DrainDue([&] { return now; });
	EXPECT_EQ(state.count, 1u);
	EXPECT_FALSE(queue.IsEmpty());

	queue.DrainDue([&] { return now; });
	EXPECT_EQ(state.count, 2u);
}

TEST(CSharpAsyncQueueTest, ClearDuringCallbackCancelsRemainingEntries) {
	AsyncCallbackQueue queue;
	Trace trace;
	ClearState clearer{&queue, &trace, 1};
	StepState skipped{&trace, 2};

	queue.Enqueue(&ClearInCallback, &clearer, 10);
	queue.Enqueue(&RecordValue, &skipped, 10);

	queue.DrainDue([] { return i64{10}; });
	EXPECT_EQ(trace.values, (std::vector<int>{1}));
	EXPECT_TRUE(queue.IsEmpty());
}

TEST(CSharpAsyncQueueTest, ReentrantDrainIsIgnored) {
	AsyncCallbackQueue queue;
	ReenterState state{&queue, 0, 0};
	Trace trace;
	StepState second{&trace, 9};

	queue.Enqueue(&ReenterDrain, &state, 0);
	queue.Enqueue(&RecordValue, &second, 0);

	queue.DrainDue([&] { return state.now; });
	EXPECT_EQ(state.calls, 1u);
	EXPECT_EQ(trace.values, (std::vector<int>{9}));
	EXPECT_TRUE(queue.IsEmpty());
}

TEST(CSharpAsyncQueueTest, ExceptionInCallbackResetsDrainingGuard) {
	AsyncCallbackQueue queue;
	Trace trace;
	StepState after{&trace, 7};

	queue.Enqueue(&ThrowCallback, nullptr, 0);
	EXPECT_THROW(queue.DrainDue([] { return i64{0}; }), std::runtime_error);

	queue.Enqueue(&RecordValue, &after, 0);
	queue.DrainDue([] { return i64{0}; });
	EXPECT_EQ(trace.values, (std::vector<int>{7}));
}

TEST(CSharpAsyncQueueTest, SupportsCustomInvokerAndConcurrentEnqueue) {
	AsyncCallbackQueue queue;
	Trace trace;
	constexpr int TOTAL = 64;
	std::vector<StepState> states;
	states.reserve(TOTAL);
	for (int i = 0; i < TOTAL; ++i) {
		states.push_back(StepState{&trace, i});
	}

	std::thread producer([&] {
		for (int i = 0; i < TOTAL; ++i) {
			queue.Enqueue(&RecordValue, &states[static_cast<size_t>(i)], 0);
		}
	});
	producer.join();

	std::vector<CustomInvokeRecord> records;
	_customRecords = &records;
	queue.DrainDue([] { return i64{0}; }, &CaptureInvoke);
	_customRecords = nullptr;

	ASSERT_EQ(records.size(), static_cast<size_t>(TOTAL));
	ASSERT_EQ(trace.values.size(), static_cast<size_t>(TOTAL));
	for (int i = 0; i < TOTAL; ++i) {
		EXPECT_EQ(records[static_cast<size_t>(i)].func, &RecordValue);
		EXPECT_EQ(records[static_cast<size_t>(i)].arg, &states[static_cast<size_t>(i)]);
		EXPECT_EQ(trace.values[static_cast<size_t>(i)], i);
	}
}
