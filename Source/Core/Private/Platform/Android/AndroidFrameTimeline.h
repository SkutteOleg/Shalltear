#pragma once

#include "Shalltear/Core/Types.h"

#include <condition_variable>
#include <mutex>

namespace Shalltear::Android {

	// 1 of the choreographer's frame timelines, CLOCK_MONOTONIC nanoseconds
	struct FrameTimeline {
		i64 vsyncId = 0;
		i64 expectedPresentNanos = 0;
		i64 deadlineNanos = 0;
	};

	inline constexpr u32 MAX_FRAME_TIMELINES = 8;

	struct VsyncInfo {
		i64 frameNanos = 0;
		u32 count = 0;
		u32 preferred = 0;
		FrameTimeline timelines[MAX_FRAME_TIMELINES];
	};

	class FrameClock {
	public:
		void OnVsync(const VsyncInfo& vsync);
		i64 ChoosePresentTime(i64 readyNanos, i64 intervalNanos);
		bool WaitForVsync(i64 dueNanos, i64 timeoutNanos);
		i64 GetRefreshNanos() const;

		bool WantsVsync(i64 nowNanos);
		void SetWake(void (*wake)(void*), void* user);
	private:
		void Demand(i64 nowNanos);
		i64 RefreshNanos() const;

		mutable std::mutex _mutex;
		std::condition_variable _vsynced;
		VsyncInfo _vsync;
		i64 _refreshNanos = 0;
		i64 _lastDueNanos = 0;
		i64 _idealNanos = 0;
		i64 _demandNanos = 0;
		bool _idle = true;
		void (*_wake)(void*) = nullptr;
		void* _wakeUser = nullptr;
	};

	i64 GetMonotonicNanos();

	FrameClock* GetFrameClock();

} // namespace Shalltear::Android
