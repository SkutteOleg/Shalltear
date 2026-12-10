#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::RHI {

	class SwapChain;

	enum class PresentPolicy : u8 {
		Fifo,
		Mailbox,

		Count,
	};

	static_assert(static_cast<u8>(PresentPolicy::Count) == 2);

	inline constexpr PresentPolicy ChoosePresentPolicy(bool vsync, bool mailboxOffered) noexcept {
		return (!vsync && mailboxOffered) ? PresentPolicy::Mailbox : PresentPolicy::Fifo;
	}

	inline constexpr bool WaitsForDisplay(PresentPolicy policy, bool presentWaitSupported) noexcept {
		return policy == PresentPolicy::Fifo && presentWaitSupported;
	}

	inline constexpr u32 PreferredSwapChainImages(PresentPolicy policy, u32 minImageCount, u32 maxImageCount, u32 framesInFlight) noexcept {
		const u32 extra = policy == PresentPolicy::Mailbox ? framesInFlight : 1u;
		const u32 floor = policy == PresentPolicy::Mailbox ? 4u : 3u;
		const u32 wanted = minImageCount + extra;
		const u32 desired = wanted > floor ? wanted : floor;
		return (maxImageCount > 0 && desired > maxImageCount) ? maxImageCount : desired;
	}

	inline constexpr f64 PRESENT_WAIT_TIMEOUT_REFRESHES = 4.0;
	inline constexpr f64 PRESENT_WAIT_TIMEOUT_MIN_SECONDS = 0.025;
	inline constexpr f64 PRESENT_WAIT_TIMEOUT_MAX_SECONDS = 0.1;
	inline constexpr u32 PRESENT_WAIT_TIMEOUT_LIMIT = 3;
	inline constexpr f64 PRESENT_WAIT_RETRY_SECONDS = 1.0;
	inline constexpr f64 PRESENT_WAIT_RETRY_MAX_SECONDS = 60.0;
	inline constexpr f64 PRESENT_SYNC_FLOOR_MARGIN_SECONDS = 0.0005;
	inline constexpr f64 PRESENT_SYNC_FLOOR_MARGIN_RATIO = 0.12;

	inline constexpr f64 PresentWaitTimeout(f64 refreshSeconds) noexcept {
		const f64 timeout = refreshSeconds * PRESENT_WAIT_TIMEOUT_REFRESHES;
		return timeout < PRESENT_WAIT_TIMEOUT_MIN_SECONDS ? PRESENT_WAIT_TIMEOUT_MIN_SECONDS
														  : (timeout > PRESENT_WAIT_TIMEOUT_MAX_SECONDS ? PRESENT_WAIT_TIMEOUT_MAX_SECONDS : timeout);
	}

	inline constexpr bool RecordPresentWaitTimeout(u32& consecutiveTimeouts) noexcept {
		if (++consecutiveTimeouts < PRESENT_WAIT_TIMEOUT_LIMIT) {
			return false;
		}
		consecutiveTimeouts = 0;
		return true;
	}

	inline constexpr f64 NextPresentWaitRetry(f64 retrySeconds) noexcept {
		const f64 doubled = retrySeconds * 2.0;
		return doubled > PRESENT_WAIT_RETRY_MAX_SECONDS ? PRESENT_WAIT_RETRY_MAX_SECONDS : doubled;
	}

	inline constexpr u32 ResolveSyncQueueDepth(bool anyDisplayWaits, bool anyVsync, u32 queueDepth) noexcept {
		if (anyDisplayWaits) {
			return queueDepth > 0 ? queueDepth : 1u;
		}
		return anyVsync ? 1u : 2u;
	}

	inline constexpr f64 PipelinedSyncFloorSeconds(f64 refreshSeconds, f64 workSeconds) noexcept {
		if (!(refreshSeconds > 0.0)) {
			return 0.0;
		}
		const f64 ratioMargin = refreshSeconds * PRESENT_SYNC_FLOOR_MARGIN_RATIO;
		const f64 margin = ratioMargin < PRESENT_SYNC_FLOOR_MARGIN_SECONDS ? ratioMargin : PRESENT_SYNC_FLOOR_MARGIN_SECONDS;
		f64 floor = refreshSeconds - margin;
		if (workSeconds > refreshSeconds) {
			floor -= (workSeconds - refreshSeconds);
		}
		return floor > 0.0 ? floor : 0.0;
	}

	struct PresentQueue {
		u32 depth = 1;
		u32 late = 0;
		u32 early = 0;
	};

	inline constexpr f64 PRESENT_LATE_SLACK_SECONDS = 0.0035;
	inline constexpr f64 PRESENT_LATE_LATENCY = 1.5;
	inline constexpr u32 PRESENT_LATE_LIMIT = 6;
	inline constexpr f64 PRESENT_EARLY_SLACK_SECONDS = 0.0045;
	inline constexpr u32 PRESENT_EARLY_RUN = 120;
	inline constexpr f64 PRESENT_WORK_UNKNOWN = -1.0;
	inline constexpr f64 PRESENT_ACQUIRE_DRAIN_RATIO = 0.25;
	inline constexpr u32 PRESENT_ACQUIRE_STALL_STREAK = 3;
	inline constexpr u32 PRESENT_ACQUIRE_DRAIN_COOLDOWN = 60;

	inline constexpr f64 ActiveFrameCPUSeconds(u64 frameStartTicks, u64 nowTicks, u64 blockedTicks, f64 ticksPerSecond) noexcept {
		if (frameStartTicks == 0 || nowTicks <= frameStartTicks || ticksPerSecond <= 0.0) {
			return 0.0;
		}
		const u64 elapsed = nowTicks - frameStartTicks;
		const u64 active = elapsed > blockedTicks ? elapsed - blockedTicks : 0;
		return static_cast<f64>(active) / ticksPerSecond;
	}

	inline constexpr bool ShouldDrainBlockedAcquire(bool acquireCrossedTick, f64 acquireSeconds, f64 activeCPUSeconds, f64 gpuSeconds,
													f64 refreshSeconds) noexcept {
		return acquireCrossedTick && acquireSeconds >= refreshSeconds * PRESENT_ACQUIRE_DRAIN_RATIO &&
			   activeCPUSeconds < refreshSeconds && gpuSeconds >= 0.0 && gpuSeconds < refreshSeconds;
	}

	inline constexpr PresentQueue AdvancePresentQueue(PresentQueue queue, f64 workSeconds, f64 latencySeconds, f64 refreshSeconds) noexcept {
		if (queue.depth <= 1) {
			const bool late = workSeconds > refreshSeconds - PRESENT_LATE_SLACK_SECONDS || latencySeconds > refreshSeconds * PRESENT_LATE_LATENCY;
			queue.late = late ? queue.late + 2 : (queue.late > 0 ? queue.late - 1 : 0);
			if (queue.late >= PRESENT_LATE_LIMIT) {
				queue = PresentQueue{2, 0, 0};
			}
			return queue;
		}
		const bool early = workSeconds >= 0.0 && workSeconds < refreshSeconds - PRESENT_EARLY_SLACK_SECONDS;
		queue.early = early ? queue.early + 1 : 0;
		if (queue.early >= PRESENT_EARLY_RUN) {
			queue = PresentQueue{1, 0, 0};
		}
		return queue;
	}

	struct FrameSync {
		u32 waitable = 0;
		u32 synced = 0;
	};

	FrameSync SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64 frameStartTicks);

} // namespace Shalltear::RHI

namespace Shalltear::GraphicsInternal {

	struct PresentCounts {
		u32 windows = 0;
		u32 vsyncWindows = 0;
		u32 displayWaitable = 0;
		u32 displaySynced = 0;
		f64 syncSeconds = 0.0;
	};

	SHALLTEAR_CORE_API PresentCounts GetLastFramePresents();

} // namespace Shalltear::GraphicsInternal
