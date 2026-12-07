#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "AudioLiveFixture.h"
#include "AudioMessages.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"

#include <chrono>
#include <thread>

using namespace AudioTesting;

namespace {

	class AudioStoppedDeviceTest : public LivePackageFixture {
	protected:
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

		static AudioCommand ListenerCommand() {
			AudioCommand command;
			command.kind = AudioCommandKind::SetListenerPresent;
			command.value = 1.0f;
			return command;
		}
	};

} // namespace

TEST_F(AudioStoppedDeviceTest, CommandsDrainWithoutCallbacks) {
	AudioSystem& audio = GetAudioSystem();
	ASSERT_TRUE(audio.GetDevice().IsOpen());
	ASSERT_TRUE(WaitForCallbacks(3));
	ApplicationEvents::Suspending.Publish(EventBus::GetGlobal(), ApplicationSuspendingEvent{});
	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	const u64 stoppedAt = Callbacks();

	const u32 capacity = audio.GetRenderer().GetCommands().GetCapacity();
	ASSERT_LT(capacity, 10000u);
	const auto start = std::chrono::steady_clock::now();
	u32 refused = 0;
	for (u32 sent = 0; sent < 10000; ++sent) {
		refused += audio.Send(ListenerCommand()) ? 0 : 1;
		if (sent % 64 == 63) {
			audio.Pump();
		}
	}
	EXPECT_EQ(refused, 0u);
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
	EXPECT_EQ(Callbacks(), stoppedAt);

	ApplicationEvents::Resumed.Publish(EventBus::GetGlobal(), ApplicationResumedEvent{});
	EXPECT_TRUE(WaitForCallbacks(stoppedAt + 3));
}

TEST_F(AudioStoppedDeviceTest, RunningDeviceAppliesNothingOnGameThread) {
	AudioDevice& device = GetAudioSystem().GetDevice();
	ASSERT_TRUE(device.IsOpen());
	ASSERT_TRUE(WaitForCallbacks(3));
	u32 applied = 0;
	auto previous = std::chrono::steady_clock::now();
	u64 seen = Callbacks();
	std::chrono::steady_clock::time_point changed{};
	for (u32 check = 0; check < 60; ++check) {
		const auto read = std::chrono::steady_clock::now();
		if (const u64 callbacks = Callbacks(); callbacks != seen) {
			seen = callbacks;
			changed = previous;
		}
		previous = read;
		const bool idle = device.ApplyWhileIdle();
		applied += idle && std::chrono::steady_clock::now() - changed < std::chrono::milliseconds(90) ? 1 : 0;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_EQ(applied, 0u);
}

#endif
