#include "TestsPCH.h"

#include "AudioLiveFixture.h"
#include "AudioMessages.h"

#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Window.h"

#include <chrono>
#include <thread>

using namespace AudioTesting;

extern "C" {
i32 ShalltearTestsAudioState();
void ShalltearTestsAudioSuspend();
void ShalltearTestsDispatchKey(const char* type, const char* key, const char* code, i32 shift);
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
}

namespace {

	constexpr i32 SUSPENDED = 1;
	constexpr i32 RUNNING = 2;

	class WebAudioTest : public LivePackageFixture {
	protected:
		str ProjectSettings() const override { return str("[Audio]\ndevice = Default\n"); }

		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			LivePackageFixture::SetUp();
		}

		void TearDown() override {
			ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
			WindowSystem::PumpEvents();
			LivePackageFixture::TearDown();
			WindowSystem::Terminate();
		}

		static u64 Callbacks() { return GetAudioSystem().GetRenderer().GetCounters().callbacks.load(); }

		template <typename Done>
		static bool Within(f64 seconds, Done done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() < seconds) {
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		}

		static bool CallbacksPass(u64 count) {
			return Within(5.0, [count] { return Callbacks() >= count; });
		}
	};

} // namespace

TEST_F(WebAudioTest, CallbackRunsOffTheGameThread) {
	const AudioDevice& device = GetAudioSystem().GetDevice();
	ASSERT_TRUE(device.IsOpen());
	EXPECT_EQ(device.GetFormat().backend, AudioBackendKind::System);
	EXPECT_EQ(device.GetFormat().name, "Web Audio");
	ASSERT_TRUE(CallbacksPass(3));
	const std::thread::id renderThread = GetAudioSystem().GetRenderer().GetCounters().renderThread.load();
	EXPECT_NE(renderThread, std::thread::id{});
	EXPECT_NE(renderThread, std::this_thread::get_id());
	EXPECT_EQ(ShalltearTestsAudioState(), RUNNING);
}

TEST_F(WebAudioTest, BlockIs128Frames) {
	const AudioDeviceFormat& format = GetAudioSystem().GetDevice().GetFormat();
	EXPECT_EQ(format.periodFrames, 128u);
	EXPECT_EQ(format.periods, 1u);
	EXPECT_GT(format.sampleRate, 0u);
	ASSERT_TRUE(CallbacksPass(8));
	const AudioRenderCounters& counters = GetAudioSystem().GetRenderer().GetCounters();
	const u64 callbacks = counters.callbacks.load();
	const u64 frames = counters.frames.load();
	EXPECT_EQ(frames % 128, 0u);
	EXPECT_LE(frames, callbacks * 128 + 128);
}

TEST_F(WebAudioTest, SuspendedContextStartsAfterAUserAction) {
	ASSERT_TRUE(CallbacksPass(3));
	ShalltearTestsAudioSuspend();
	ASSERT_TRUE(Within(2.0, [] { return ShalltearTestsAudioState() == SUSPENDED; }));
	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	const u64 waiting = Callbacks();

	AudioCommand command;
	command.kind = AudioCommandKind::SetListenerPresent;
	command.value = 1.0f;
	u32 refused = 0;
	for (u32 sent = 0; sent < 10000; ++sent) {
		refused += GetAudioSystem().Send(command) ? 0 : 1;
	}
	EXPECT_EQ(refused, 0u);
	EXPECT_EQ(Callbacks(), waiting);

	ShalltearTestsDispatchKey("keydown", "a", "KeyA", 0);
	ShalltearTestsDispatchKey("keyup", "a", "KeyA", 0);
	EXPECT_TRUE(Within(2.0, [] { return ShalltearTestsAudioState() == RUNNING; }));
	EXPECT_TRUE(CallbacksPass(waiting + 3));
}

TEST_F(WebAudioTest, HiddenPageSuspendsTheContext) {
	ASSERT_TRUE(CallbacksPass(3));
	ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 0, 0);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(GetAudioSystem().GetDevice().IsSuspended());
	EXPECT_TRUE(Within(2.0, [] { return ShalltearTestsAudioState() == SUSPENDED; }));

	ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(GetAudioSystem().GetDevice().IsSuspended());
	EXPECT_TRUE(Within(2.0, [] { return ShalltearTestsAudioState() == RUNNING; }));
	const u64 shown = Callbacks();
	EXPECT_TRUE(CallbacksPass(shown + 3));
}
