#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Library.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Module/ModuleSystem.h"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace Shalltear;

extern "C" __attribute__((visibility("default"))) void ShalltearExecutableImageProbe() {}

namespace {

	Android::Record Make(Android::RecordKind kind, i32 value = 0) {
		Android::Record record;
		record.kind = kind;
		record.value = value;
		return record;
	}

	std::atomic<int> _entries{0};
	std::atomic<int> _lastArgumentCount{0};
	str _lastArgument;

	int CountingEntry(int argc, char** argv) {
		_lastArgumentCount.store(argc);
		_lastArgument = argc > 2 ? argv[2] : "";
		_entries.fetch_add(1);
		return 0;
	}

	bool WaitUntilStopped(const Android::Bridge& bridge) {
		for (int poll = 0; poll < 1000 && bridge.IsGameRunning(); ++poll) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return !bridge.IsGameRunning();
	}

	f64 SecondsSince(std::chrono::steady_clock::time_point start) {
		return std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
	}

} // namespace

TEST(AndroidBridgeTest, RecordsArriveInOrder) {
	Android::EventQueue queue;
	queue.Post(Make(Android::RecordKind::Start));
	queue.Post(Make(Android::RecordKind::Resume));
	queue.Post(Make(Android::RecordKind::Focus, 1));

	std::vector<Android::Record> records;
	ASSERT_EQ(queue.Drain(records), 3u);
	EXPECT_EQ(records[0].kind, Android::RecordKind::Start);
	EXPECT_EQ(records[1].kind, Android::RecordKind::Resume);
	EXPECT_EQ(records[2].kind, Android::RecordKind::Focus);
	EXPECT_EQ(records[2].value, 1);
	EXPECT_LT(records[0].sequence, records[1].sequence);
	EXPECT_LT(records[1].sequence, records[2].sequence);
	EXPECT_FALSE(records[0].awaited);

	records.clear();
	EXPECT_EQ(queue.Drain(records), 0u);
}

TEST(AndroidBridgeTest, WaitWakesOnPost) {
	Android::EventQueue queue;
	EXPECT_FALSE(queue.Wait(0.0));
	std::thread poster([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		queue.Post(Make(Android::RecordKind::Pause));
	});
	const auto start = std::chrono::steady_clock::now();
	EXPECT_TRUE(queue.Wait(10.0));
	const f64 waited = SecondsSince(start);
	poster.join();
	EXPECT_GE(waited, 0.03);
	EXPECT_LT(waited, 5.0);
}

TEST(AndroidBridgeTest, PostAndWaitReturnsAfterAcknowledge) {
	Android::EventQueue queue;
	std::atomic<bool> returned{false};
	std::thread activity([&] {
		queue.PostAndWait(Make(Android::RecordKind::SurfaceDestroyed));
		returned.store(true);
	});
	ASSERT_TRUE(queue.Wait(10.0));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	EXPECT_FALSE(returned.load());

	std::vector<Android::Record> records;
	ASSERT_EQ(queue.Drain(records), 1u);
	EXPECT_TRUE(records[0].awaited);
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	EXPECT_FALSE(returned.load());

	queue.Acknowledge(records[0].sequence);
	activity.join();
	EXPECT_TRUE(returned.load());
}

TEST(AndroidBridgeTest, PostAndWaitReturnsOnceGameExited) {
	Android::EventQueue queue;
	std::atomic<bool> returned{false};
	std::thread activity([&] {
		queue.PostAndWait(Make(Android::RecordKind::SurfaceDestroyed));
		returned.store(true);
	});
	ASSERT_TRUE(queue.Wait(10.0));
	queue.Close();
	activity.join();
	EXPECT_TRUE(returned.load());

	queue.PostAndWait(Make(Android::RecordKind::SurfaceDestroyed));
	std::vector<Android::Record> records;
	EXPECT_EQ(queue.Drain(records), 1u);
}

TEST(AndroidBridgeTest, NoVMReportsNotAvailable) {
	if (Android::GetVM()) {
		GTEST_SKIP() << "a VM exists in the test package";
	}
	EXPECT_EQ(Android::GetVM(), nullptr);
	EXPECT_EQ(Android::GetAssetManager(), nullptr);
	EXPECT_EQ(Android::GetBridge().GetHooks().finishActivity, nullptr);
	EXPECT_FALSE(Android::GetBridge().HasGameStarted());

	const NativeApplicationHandle handle = Application::GetNativeHandle();
	EXPECT_EQ(handle.javaVM, nullptr);
	EXPECT_EQ(handle.activity, nullptr);
	Application::Quit();
}

TEST(AndroidBridgeTest, ErrorDialogReachesItsHook) {
	static str shown;
	const Android::JavaHooks before = Android::GetBridge().GetHooks();
	Android::JavaHooks hooks = before;
	hooks.showErrorDialog = [](std::string_view title, std::string_view text) {
		shown = str(title) + "|" + str(text);
		return true;
	};
	Android::GetBridge().SetHooks(hooks);
	EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
	EXPECT_EQ(shown, "Game|No driver");
	hooks.showErrorDialog = nullptr;
	Android::GetBridge().SetHooks(hooks);
	EXPECT_FALSE(Application::ShowErrorDialog("Game", "No driver"));
	Android::GetBridge().SetHooks(before);
}

TEST(AndroidBridgeTest, SecondStartSwapsTheActivity) {
	_entries.store(0);
	int first = 0;
	int second = 0;
	Android::Bridge bridge;

	Android::StartInfo info;
	info.activity = &first;
	info.arguments = {"ShalltearPlayer", "--frames", "3"};
	EXPECT_TRUE(bridge.Start(std::move(info), &CountingEntry));

	Android::StartInfo again;
	again.activity = &second;
	again.arguments = {"ShalltearPlayer", "--frames", "9"};
	EXPECT_FALSE(bridge.Start(std::move(again), &CountingEntry));
	EXPECT_EQ(bridge.GetActivity(), &second);

	ASSERT_TRUE(WaitUntilStopped(bridge));
	EXPECT_EQ(_entries.load(), 1);
	EXPECT_EQ(_lastArgumentCount.load(), 3);
	EXPECT_EQ(_lastArgument, "3");

	std::vector<Android::Record> records;
	bridge.GetQueue().Drain(records);
	ASSERT_EQ(records.size(), 1u);
	EXPECT_EQ(records[0].kind, Android::RecordKind::ActivityReplaced);
	EXPECT_EQ(records[0].pointer, &first);
}

TEST(AndroidLibraryTest, ExecutableImageHasTheEngine) {
	const void* image = Platform::GetExecutableImage();
	ASSERT_NE(image, nullptr);
	EXPECT_EQ(image, TestPlatform::ImageOf(reinterpret_cast<const void*>(&Application::Quit)));
	EXPECT_EQ(ModuleSystem::FindSymbol(image, "ShalltearExecutableImageProbe"), reinterpret_cast<void*>(&ShalltearExecutableImageProbe));
	EXPECT_NE(image, TestPlatform::GetSystemImage());
}
