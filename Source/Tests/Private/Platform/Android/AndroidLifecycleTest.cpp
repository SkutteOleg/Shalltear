#include "TestsPCH.h"

#include "Graphics/PresentPolicy.h"
#include "Platform/Android/AndroidBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window.h"

#include <android/native_window.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace Shalltear;

namespace {

	constexpr i32 TRIM_MEMORY_COMPLETE = 80;

	Android::Record Make(Android::RecordKind kind, i32 value = 0) {
		Android::Record record;
		record.kind = kind;
		record.value = value;
		return record;
	}

	void Post(const Android::Record& record) {
		Android::GetBridge().GetQueue().Post(record);
	}

	class LifecycleLog : public Object {
	public:
		Vector<str> seen{GetMemoryResource(MemTag::Platform)};

		void OnSuspending(const ApplicationSuspendingEvent&) { seen.emplace_back("suspending"); }
		void OnSurface(const WindowSurfaceEvent& event) { seen.emplace_back(event.available ? "surface" : "no surface"); }
	};

	class AndroidLifecycleTest : public ::testing::Test {
	protected:
		Handle<Window> _window;
		bool _initialized = false;

		void SetUp() override {
			if (!Android::GetVM()) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			WindowSystem::Initialize();
			_initialized = true;
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(PumpUntil([this] { return _window.IsValid() && _window->IsVisible(); }));
		}

		void TearDown() override {
			if (!_initialized) {
				return;
			}
			if (RenderSystem::IsInitialized()) {
				RenderSystem::Terminate();
			}
			WindowSystem::Terminate();
		}

		template <typename Done>
		static bool PumpUntil(Done done) {
			for (int poll = 0; poll < 200 && !done(); ++poll) {
				WindowSystem::WaitEvents(0.05);
				WindowSystem::PumpEvents();
			}
			return done();
		}

		bool StartRenderer() {
			RenderSystem::Initialize();
			return RenderSystem::IsRenderingAvailable();
		}

		ANativeWindow* HeldSurface() const {
			auto* surface = static_cast<ANativeWindow*>(_window->GetNativeHandle().window);
			if (surface) {
				::ANativeWindow_acquire(surface);
			}
			return surface;
		}

		void GiveSurface(ANativeWindow* surface, Android::RecordKind kind = Android::RecordKind::SurfaceCreated, Vec2I sizePx = {}) {
			Android::Record record = Make(kind);
			record.pointer = surface;
			record.width = sizePx.x;
			record.height = sizePx.y;
			Post(record);
		}

		static void DestroySurfaceAndWait() {
			std::atomic<bool> released{false};
			std::thread activity([&released] {
				Android::GetBridge().GetQueue().PostAndWait(Make(Android::RecordKind::SurfaceDestroyed));
				released = true;
			});
			PumpUntil([&released] { return released.load(); });
			activity.join();
		}
	};

} // anonymous namespace

TEST_F(AndroidLifecycleTest, SurfaceLossDuringALoad) {
	if (!StartRenderer()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderSystem::RenderAll();
	ANativeWindow* surface = HeldSurface();
	ASSERT_NE(surface, nullptr);

	std::atomic<bool> released{false};
	std::thread activity([&] {
		Android::GetBridge().GetQueue().PostAndWait(Make(Android::RecordKind::SurfaceDestroyed));
		released = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	EXPECT_FALSE(released.load());
	WindowSystem::PumpEvents();
	activity.join();
	EXPECT_TRUE(released.load());
	EXPECT_FALSE(_window->IsVisible());

	RenderSystem::RenderAll();
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 0u);

	GiveSurface(surface);
	ASSERT_TRUE(PumpUntil([this] { return _window->IsVisible(); }));
	RenderSystem::RenderAll();
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

TEST_F(AndroidLifecycleTest, ActivityRecreatedWhileStopped) {
	if (!StartRenderer()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderSystem::RenderAll();
	ANativeWindow* surface = HeldSurface();
	ASSERT_NE(surface, nullptr);
	Post(Make(Android::RecordKind::Pause));
	Post(Make(Android::RecordKind::Stop));
	DestroySurfaceAndWait();
	Post(Make(Android::RecordKind::Destroy, 0));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(_window.IsValid());
	EXPECT_FALSE(_window->IsVisible());

	Post(Make(Android::RecordKind::Start));
	GiveSurface(surface);
	Post(Make(Android::RecordKind::Resume));
	ASSERT_TRUE(PumpUntil([this] { return _window->IsVisible(); }));
	RenderSystem::RenderAll();
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

TEST_F(AndroidLifecycleTest, SurfaceLossDuringADeviceRebuild) {
	if (!StartRenderer()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderSystem::RenderAll();
	ANativeWindow* surface = HeldSurface();
	ASSERT_NE(surface, nullptr);
	RenderSystem::GetDevice()->SimulateLoss();
	DestroySurfaceAndWait();
	for (int frame = 0; frame < 4; ++frame) {
		WindowSystem::PumpEvents();
		RenderSystem::RenderAll();
	}
	EXPECT_TRUE(RenderSystem::IsRenderingAvailable());

	GiveSurface(surface);
	ASSERT_TRUE(PumpUntil([this] { return _window->IsVisible(); }));
	for (int frame = 0; frame < 4; ++frame) {
		WindowSystem::PumpEvents();
		RenderSystem::RenderAll();
	}
	EXPECT_FALSE(RenderSystem::GetDevice()->IsLost());
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

TEST_F(AndroidLifecycleTest, ResizeStorm) {
	if (!StartRenderer()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ANativeWindow* surface = static_cast<ANativeWindow*>(_window->GetNativeHandle().window);
	ASSERT_NE(surface, nullptr);
	const Vec2I native(::ANativeWindow_getWidth(surface), ::ANativeWindow_getHeight(surface));
	for (i32 frame = 0; frame < 100; ++frame) {
		const Vec2I size(native.x - (frame % 10) * 16, native.y - (frame % 7) * 16);
		GiveSurface(HeldSurface(), Android::RecordKind::SurfaceChanged, size);
		WindowSystem::PumpEvents();
		ASSERT_EQ(_window->GetClientSize(), size) << "frame " << frame;
		RenderSystem::RenderAll();
	}
	GiveSurface(HeldSurface(), Android::RecordKind::SurfaceChanged, native);
	WindowSystem::PumpEvents();
	RenderSystem::RenderAll();
	EXPECT_EQ(_window->GetClientSize(), native);
	EXPECT_FALSE(RenderSystem::GetDevice()->IsLost());
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

TEST_F(AndroidLifecycleTest, SuspendingArrivesBeforeTheSurfaceGoes) {
	LifecycleLog log;
	ApplicationEvents::Suspending.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(&log), &LifecycleLog::OnSuspending);
	WindowEvents::SurfaceChanged.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(&log), &LifecycleLog::OnSurface);
	ANativeWindow* surface = HeldSurface();
	ASSERT_NE(surface, nullptr);
	Post(Make(Android::RecordKind::Pause));
	DestroySurfaceAndWait();
	Post(Make(Android::RecordKind::Resume));
	GiveSurface(surface);
	ASSERT_TRUE(PumpUntil([this] { return _window->IsVisible(); }));
	EventBus::GetGlobal().UnsubscribeAll(log.GetInstanceId());

	ASSERT_GE(log.seen.size(), 3u);
	EXPECT_EQ(log.seen[0], "suspending");
	EXPECT_EQ(log.seen[1], "no surface");
	EXPECT_EQ(log.seen.back(), "surface");
}

TEST_F(AndroidLifecycleTest, MemoryLowFreesUnreferencedAssets) {
	const std::filesystem::path root = std::filesystem::path(FileSystem::GetUserDataDirectory().ToString()) / "LifecycleProject";
	std::error_code ec;
	std::filesystem::create_directories(root, ec);
	std::ofstream(root / "Note.txt") << "freed when memory runs low";
	FileSystem::Mount("project", Path(root.generic_string()));
	AssetDatabase::Initialize();
	Asset* note = AssetDatabase::LoadAsset(Path("project://Note.txt"));
	ASSERT_NE(note, nullptr);
	const Guid id = note->assetId;
	AssetDatabase::UnloadAsset(note);
	ASSERT_NE(AssetDatabase::FindLoadedByGuid(id), nullptr);

	Post(Make(Android::RecordKind::TrimMemory, TRIM_MEMORY_COMPLETE));
	WindowSystem::PumpEvents();
	EXPECT_EQ(AssetDatabase::FindLoadedByGuid(id), nullptr);

	AssetDatabase::Terminate();
	FileSystem::Unmount("project");
	std::filesystem::remove_all(root, ec);
}
