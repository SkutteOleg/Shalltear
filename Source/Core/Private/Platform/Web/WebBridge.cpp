#include "Platform/Web/WebBridge.h"

#include <algorithm>
#include <climits>
#include <cstdint>

#include <emscripten/emscripten.h>
#include <emscripten/threading.h>

namespace Shalltear::Web {

	namespace {

		constinit Ring _ring;
		constinit RingLayout _layout;

		volatile void* WaitAddress(std::atomic<u32>& counter) {
			return reinterpret_cast<volatile void*>(&counter);
		}

	} // anonymous namespace

	bool Ring::Post(const Record& record) {
		const u32 at = written.load(std::memory_order_relaxed);
		if (at - read.load(std::memory_order_acquire) >= RING_CAPACITY) {
			return false;
		}
		records[at % RING_CAPACITY] = record;
		written.store(at + 1, std::memory_order_release);
		emscripten_futex_wake(WaitAddress(written), INT_MAX);
		return true;
	}

	size_t Ring::Drain(std::span<Record> out) {
		const u32 end = written.load(std::memory_order_acquire);
		const u32 begin = read.load(std::memory_order_relaxed);
		const u32 count = static_cast<u32>(std::min<size_t>(end - begin, out.size()));
		for (u32 i = 0; i < count; ++i) {
			out[i] = records[(begin + i) % RING_CAPACITY];
		}
		read.store(begin + count, std::memory_order_release);
		return count;
	}

	bool Ring::Wait(f64 timeoutSeconds) {
		const u32 seen = written.load(std::memory_order_acquire);
		if (seen == read.load(std::memory_order_relaxed) && timeoutSeconds > 0.0) {
			emscripten_futex_wait(WaitAddress(written), seen, timeoutSeconds * 1000.0);
		}
		return written.load(std::memory_order_acquire) != read.load(std::memory_order_relaxed);
	}

	bool Ring::FindLatest(RecordKind kind, Record& out) const {
		const u32 end = written.load(std::memory_order_acquire);
		const u32 begin = read.load(std::memory_order_relaxed);
		for (u32 at = end; at != begin; --at) {
			const Record& record = records[(at - 1) % RING_CAPACITY];
			if (record.kind == kind) {
				out = record;
				return true;
			}
		}
		return false;
	}

	Ring& GetRing() {
		return _ring;
	}

} // namespace Shalltear::Web

extern "C" EMSCRIPTEN_KEEPALIVE const Shalltear::Web::RingLayout* ShalltearWebRingLayout() {
	using namespace Shalltear;
	Web::_layout = Web::RingLayout{Web::RING_LAYOUT_VERSION, static_cast<u32>(sizeof(Web::Record)), Web::RING_CAPACITY,
								   static_cast<u32>(reinterpret_cast<uintptr_t>(&Web::GetRing()))};
	return &Web::_layout;
}
