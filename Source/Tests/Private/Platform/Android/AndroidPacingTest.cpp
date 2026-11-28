#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidFrameTimeline.h"
#include "Platform/Android/AndroidServices.h"

#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <thread>

using namespace Shalltear;

namespace {

	class AndroidPacingTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!Android::GetVM()) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			_target = Time::GetTargetFrameRate();
			WindowSystem::Initialize();
			_initialized = true;
		}

		void TearDown() override {
			if (_initialized) {
				Time::SetTargetFrameRate(_target);
				WindowSystem::Terminate();
			}
		}

		static bool PumpUntilVisible(Handle<Window> window) {
			for (int poll = 0; poll < 200 && window.IsValid() && !window->IsVisible(); ++poll) {
				WindowSystem::WaitEvents(0.05);
				WindowSystem::PumpEvents();
			}
			WindowSystem::PumpEvents();
			return window.IsValid() && window->IsVisible();
		}

		i32 _target = -1;
		bool _initialized = false;
	};

} // namespace

TEST_F(AndroidPacingTest, RequestsTheTargetRate) {
	Time::SetTargetFrameRate(-1);
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	Android::FrameRateRequest request = Android::GetFrameRateRequest();
	EXPECT_EQ(request.rate, 0.0f);
	EXPECT_EQ(request.result, 0);

	Time::SetTargetFrameRate(30);
	WindowSystem::PumpEvents();
	request = Android::GetFrameRateRequest();
	EXPECT_EQ(request.rate, 30.0f);
	EXPECT_EQ(request.result, 0);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Android::GetFrameRateRequest().count, request.count);

	Time::SetTargetFrameRate(-1);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Android::GetFrameRateRequest().rate, 0.0f);
	EXPECT_EQ(Android::GetFrameRateRequest().count, request.count + 1);
}

TEST_F(AndroidPacingTest, ChoreographerDeliversTimelines) {
	Android::FrameClock* clock = Android::GetFrameClock();
	ASSERT_NE(clock, nullptr);
	i64 asked = 0;
	i64 due = 0;
	for (int poll = 0; poll < 100 && due == 0; ++poll) {
		asked = Android::GetMonotonicNanos();
		due = clock->ChoosePresentTime(asked, 0);
		if (due == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
	}
	ASSERT_GT(due, asked);
	EXPECT_LT(due - asked, 500'000'000);
	EXPECT_TRUE(clock->WaitForVsync(due, 200'000'000));
	EXPECT_GT(clock->GetRefreshNanos(), 4'000'000);
	EXPECT_LT(clock->GetRefreshNanos(), 50'000'000);
}
