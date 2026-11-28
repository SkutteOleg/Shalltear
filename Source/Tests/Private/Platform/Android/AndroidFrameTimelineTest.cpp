#include "TestsPCH.h"

#include "Platform/Android/AndroidFrameTimeline.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace Shalltear;

namespace {

	constexpr i64 REFRESH = 16'666'667;
	constexpr i64 MILLISECOND = 1'000'000;

	Android::VsyncInfo Vsync(i64 frameNanos, u32 preferred = 0) {
		Android::VsyncInfo vsync;
		vsync.frameNanos = frameNanos;
		vsync.count = 3;
		vsync.preferred = preferred;
		for (u32 i = 0; i < vsync.count; ++i) {
			const i64 expected = frameNanos + static_cast<i64>(i + 2) * REFRESH;
			vsync.timelines[i] = Android::FrameTimeline{static_cast<i64>(i + 1), expected, expected - REFRESH};
		}
		return vsync;
	}

} // namespace

TEST(AndroidFrameTimelineTest, SyncWaitsForTheQueuedFrame) {
	Android::FrameClock clock;
	const i64 start = Android::GetMonotonicNanos();
	clock.OnVsync(Vsync(start));
	const i64 due = clock.ChoosePresentTime(start + MILLISECOND, 0);
	ASSERT_EQ(due, start + 2 * REFRESH);
	EXPECT_EQ(clock.GetRefreshNanos(), REFRESH);

	std::atomic<bool> finished{false};
	bool shown = false;
	std::thread sync([&] {
		shown = clock.WaitForVsync(due, 5'000 * MILLISECOND);
		finished = true;
	});
	clock.OnVsync(Vsync(start + REFRESH));
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	EXPECT_FALSE(finished);
	clock.OnVsync(Vsync(due));
	sync.join();
	EXPECT_TRUE(shown);

	EXPECT_FALSE(clock.WaitForVsync(due + 2 * REFRESH, MILLISECOND));
}

TEST(AndroidFrameTimelineTest, MissedDeadlineMovesToTheNextTimeline) {
	const i64 start = Android::GetMonotonicNanos();
	Android::FrameClock inTime;
	inTime.OnVsync(Vsync(start));
	EXPECT_EQ(inTime.ChoosePresentTime(start + REFRESH, 0), start + 2 * REFRESH);

	Android::FrameClock late;
	late.OnVsync(Vsync(start));
	EXPECT_EQ(late.ChoosePresentTime(start + REFRESH + 1, 0), start + 3 * REFRESH);

	Android::FrameClock pastEvery;
	pastEvery.OnVsync(Vsync(start));
	EXPECT_EQ(pastEvery.ChoosePresentTime(start + 10 * REFRESH, 0), start + 11 * REFRESH);

	Android::FrameClock preferred;
	preferred.OnVsync(Vsync(start, 1));
	EXPECT_EQ(preferred.ChoosePresentTime(start, 0), start + 3 * REFRESH);
}

TEST(AndroidFrameTimelineTest, TargetRateSpacesThePresents) {
	const i64 start = Android::GetMonotonicNanos();
	Android::FrameClock paced;
	paced.OnVsync(Vsync(start));
	const i64 first = paced.ChoosePresentTime(start + MILLISECOND, 2 * REFRESH);
	paced.OnVsync(Vsync(start + REFRESH));
	EXPECT_EQ(paced.ChoosePresentTime(start + REFRESH + MILLISECOND, 2 * REFRESH) - first, 2 * REFRESH);

	Android::FrameClock unpaced;
	unpaced.OnVsync(Vsync(start));
	const i64 next = unpaced.ChoosePresentTime(start + MILLISECOND, 0);
	unpaced.OnVsync(Vsync(start + REFRESH));
	EXPECT_EQ(unpaced.ChoosePresentTime(start + REFRESH + MILLISECOND, 0) - next, REFRESH);
}

TEST(AndroidFrameTimelineTest, NothingBeforeTheFirstVsync) {
	Android::FrameClock clock;
	EXPECT_EQ(clock.ChoosePresentTime(Android::GetMonotonicNanos(), 0), 0);
	EXPECT_EQ(clock.GetRefreshNanos(), REFRESH);
}
