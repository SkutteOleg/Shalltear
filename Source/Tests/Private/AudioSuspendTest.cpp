#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "AudioLiveFixture.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"

#include <chrono>
#include <thread>

using namespace AudioTesting;

namespace {

	class AudioSuspendTest : public LivePackageFixture {
	protected:
		str ProjectSettings() const override { return str("[Audio]\ndevice = None\n"); }

		static u64 Callbacks() { return GetAudioSystem().GetRenderer().GetCounters().callbacks.load(); }

		static bool WaitForCallbacks(u64 callbacks) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while (Callbacks() < callbacks) {
				if (std::chrono::steady_clock::now() > deadline) {
					return false;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return true;
		}
	};

} // namespace

TEST_F(AudioSuspendTest, DeviceStopsOnSuspending) {
	const AudioDevice& device = GetAudioSystem().GetDevice();
	ASSERT_TRUE(device.IsOpen());
	ASSERT_TRUE(WaitForCallbacks(3));

	ApplicationEvents::Suspending.Publish(EventBus::GetGlobal(), ApplicationSuspendingEvent{});
	EXPECT_TRUE(device.IsSuspended());
	const u64 stoppedAt = Callbacks();
	std::this_thread::sleep_for(std::chrono::milliseconds(60));
	EXPECT_LE(Callbacks(), stoppedAt + 1);
	EXPECT_EQ(device.GetEvents().Stops(), 0u);

	ApplicationEvents::Resumed.Publish(EventBus::GetGlobal(), ApplicationResumedEvent{});
	EXPECT_FALSE(device.IsSuspended());
	EXPECT_TRUE(WaitForCallbacks(stoppedAt + 5));
	EXPECT_EQ(device.GetEvents().Restarts(), 0u);
}

#endif
