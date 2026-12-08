#include "AsyncCallbackQueue.h"

#include <chrono>

#include <emscripten/emscripten.h>

extern "C" {
void ShalltearCSharpInvokeAsync(void* func, void* arg);
}

namespace Shalltear::CSharpImpl {

	namespace {

		constexpr i64 NANOSECONDS_PER_MILLISECOND = 1'000'000;

		AsyncCallbackQueue& GetWebAsyncQueue() {
			[[clang::no_destroy]] static AsyncCallbackQueue queue;
			return queue;
		}

		i64 NowNanoseconds() {
			return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		void InvokeWebAsync(AsyncCallbackQueue::CallbackFn func, void* arg) {
			ShalltearCSharpInvokeAsync(reinterpret_cast<void*>(func), arg);
		}

	} // anonymous namespace

	void PumpPlatformAsync() {
		GetWebAsyncQueue().DrainDue(&NowNanoseconds, &InvokeWebAsync);
	}

	void ClearPlatformAsync() {
		GetWebAsyncQueue().Clear();
	}

} // namespace Shalltear::CSharpImpl

extern "C" void emscripten_async_call(em_arg_callback_func func, void* arg, int millis) {
	using namespace Shalltear;
	using namespace Shalltear::CSharpImpl;
	const i64 now = NowNanoseconds();
	const bool nextFrameOnly = millis < 0;
	const i64 delay = millis > 0 ? static_cast<i64>(millis) * NANOSECONDS_PER_MILLISECOND : 0;
	GetWebAsyncQueue().Enqueue(func, arg, now + delay, nextFrameOnly);
}
