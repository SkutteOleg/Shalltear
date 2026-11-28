#include "Platform/Android/AndroidFrameTimeline.h"

#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <chrono>

#include <pthread.h>
#include <time.h>

#include <android/choreographer.h>
#include <android/looper.h>

namespace Shalltear::Android {

	namespace {

		constexpr i64 DEFAULT_REFRESH_NANOS = 16'666'667;
		constexpr i64 DEMAND_NANOS = 1'000'000'000;
		constexpr auto StartTimeout = std::chrono::seconds(2);

		struct ChoreographerThread {
			FrameClock clock;
			std::mutex mutex;
			std::condition_variable started;
			bool done = false;
			bool ready = false;
			bool posted = false;
		};

		void OnFrame(const AChoreographerFrameCallbackData* data, void* user) {
			auto* thread = static_cast<ChoreographerThread*>(user);
			thread->posted = false;
			VsyncInfo vsync;
			vsync.frameNanos = ::AChoreographerFrameCallbackData_getFrameTimeNanos(data);
			const size_t length = ::AChoreographerFrameCallbackData_getFrameTimelinesLength(data);
			vsync.count = static_cast<u32>(std::min<size_t>(length, MAX_FRAME_TIMELINES));
			vsync.preferred = static_cast<u32>(::AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex(data));
			for (u32 i = 0; i < vsync.count; ++i) {
				vsync.timelines[i].vsyncId = ::AChoreographerFrameCallbackData_getFrameTimelineVsyncId(data, i);
				vsync.timelines[i].expectedPresentNanos = ::AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos(data, i);
				vsync.timelines[i].deadlineNanos = ::AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos(data, i);
			}
			thread->clock.OnVsync(vsync);
		}

		void WakeLooper(void* looper) {
			::ALooper_wake(static_cast<ALooper*>(looper));
		}

		void* RunChoreographer(void* user) {
			auto* thread = static_cast<ChoreographerThread*>(user);
			::pthread_setname_np(::pthread_self(), "ShalltearVsync");
			ALooper* looper = ::ALooper_prepare(0);
			AChoreographer* choreographer = looper ? ::AChoreographer_getInstance() : nullptr;
			if (looper) {
				::ALooper_acquire(looper);
				thread->clock.SetWake(&WakeLooper, looper);
			}
			{
				std::lock_guard lock(thread->mutex);
				thread->done = true;
				thread->ready = choreographer != nullptr;
			}
			thread->started.notify_all();
			if (!choreographer) {
				return nullptr;
			}
			for (;;) {
				if (!thread->posted && thread->clock.WantsVsync(GetMonotonicNanos())) {
					thread->posted = true;
					::AChoreographer_postVsyncCallback(choreographer, &OnFrame, thread);
				}
				::ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
			}
		}

		ChoreographerThread* StartChoreographer() {
			auto* thread = new ChoreographerThread();
			pthread_t handle{};
			if (::pthread_create(&handle, nullptr, &RunChoreographer, thread) != 0) {
				SLT_LOG_WARN("Graphics", "the choreographer's thread didn't start (frames paced without the display's timeline)");
				delete thread;
				return nullptr;
			}
			::pthread_detach(handle);
			std::unique_lock lock(thread->mutex);
			thread->started.wait_for(lock, StartTimeout, [thread] { return thread->done; });
			if (!thread->ready) {
				SLT_LOG_WARN("Graphics", "no choreographer on its thread (frames paced without the display's timeline)");
				// not freed (thread may start late and use it)
				return nullptr;
			}
			return thread;
		}

	} // anonymous namespace

	i64 GetMonotonicNanos() {
		timespec now{};
		::clock_gettime(CLOCK_MONOTONIC, &now);
		return static_cast<i64>(now.tv_sec) * 1'000'000'000 + static_cast<i64>(now.tv_nsec);
	}

	void FrameClock::OnVsync(const VsyncInfo& vsync) {
		{
			std::lock_guard lock(_mutex);
			const i64 previous = _vsync.frameNanos;
			_vsync = vsync;
			_vsync.count = std::min(vsync.count, MAX_FRAME_TIMELINES);
			_vsync.preferred = _vsync.count > 0 ? std::min(vsync.preferred, _vsync.count - 1) : 0;
			i64 refresh = 0;
			if (_vsync.count >= 2) {
				refresh = _vsync.timelines[1].expectedPresentNanos - _vsync.timelines[0].expectedPresentNanos;
			} else if (previous > 0 && vsync.frameNanos > previous) {
				refresh = vsync.frameNanos - previous;
			}
			if (refresh > 0) {
				_refreshNanos = refresh;
			}
		}
		_vsynced.notify_all();
	}

	i64 FrameClock::ChoosePresentTime(i64 readyNanos, i64 intervalNanos) {
		std::lock_guard lock(_mutex);
		Demand(GetMonotonicNanos());
		if (_vsync.count == 0) {
			return 0;
		}
		const i64 refresh = RefreshNanos();
		const i64 half = refresh / 2;
		const i64 ideal = intervalNanos > 0 && _idealNanos > 0 ? _idealNanos + intervalNanos : 0;
		const i64 earliest = std::max(ideal - half, _lastDueNanos > 0 ? _lastDueNanos + half : 0);
		i64 due = 0;
		for (u32 i = _vsync.preferred; i < _vsync.count; ++i) {
			const FrameTimeline& timeline = _vsync.timelines[i];
			if (timeline.deadlineNanos >= readyNanos && timeline.expectedPresentNanos >= earliest) {
				due = timeline.expectedPresentNanos;
				break;
			}
		}
		if (due == 0) {
			const FrameTimeline& last = _vsync.timelines[_vsync.count - 1];
			const i64 late = std::max(readyNanos - last.deadlineNanos, earliest - last.expectedPresentNanos);
			due = last.expectedPresentNanos + std::max<i64>(1, (late + refresh - 1) / refresh) * refresh;
		}
		_idealNanos = intervalNanos <= 0 ? 0 : (ideal == 0 || due - ideal >= intervalNanos ? due : ideal);
		_lastDueNanos = due;
		return due;
	}

	bool FrameClock::WaitForVsync(i64 dueNanos, i64 timeoutNanos) {
		std::unique_lock lock(_mutex);
		Demand(GetMonotonicNanos());
		const i64 shownFrom = dueNanos - RefreshNanos() / 2;
		const i64 limit = dueNanos + timeoutNanos;
		while (_vsync.frameNanos < shownFrom) {
			const i64 now = GetMonotonicNanos();
			if (now >= limit) {
				return false;
			}
			_vsynced.wait_for(lock, std::chrono::nanoseconds(limit - now));
		}
		return true;
	}

	i64 FrameClock::GetRefreshNanos() const {
		std::lock_guard lock(_mutex);
		return RefreshNanos();
	}

	bool FrameClock::WantsVsync(i64 nowNanos) {
		std::lock_guard lock(_mutex);
		const bool wanted = _demandNanos != 0 && nowNanos - _demandNanos < DEMAND_NANOS;
		_idle = !wanted;
		return wanted;
	}

	void FrameClock::SetWake(void (*wake)(void*), void* user) {
		std::lock_guard lock(_mutex);
		_wake = wake;
		_wakeUser = user;
	}

	void FrameClock::Demand(i64 nowNanos) {
		_demandNanos = nowNanos;
		if (_idle && _wake) {
			_idle = false;
			_wake(_wakeUser);
		}
	}

	i64 FrameClock::RefreshNanos() const {
		return _refreshNanos > 0 ? _refreshNanos : DEFAULT_REFRESH_NANOS;
	}

	FrameClock* GetFrameClock() {
		static ChoreographerThread* const thread = StartChoreographer();
		return thread ? &thread->clock : nullptr;
	}

} // namespace Shalltear::Android
