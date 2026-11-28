#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <android/native_window.h>

using namespace Shalltear;

namespace {

	class AndroidWindowTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!Android::GetVM()) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			WindowSystem::Initialize();
			_initialized = true;
		}

		void TearDown() override {
			if (_initialized) {
				WindowSystem::Terminate();
			}
		}

		static bool PumpUntilVisible(Handle<Window> window) {
			for (int poll = 0; poll < 200 && window.IsValid() && !window->IsVisible(); ++poll) {
				WindowSystem::WaitEvents(0.05);
				WindowSystem::PumpEvents();
			}
			return window.IsValid() && window->IsVisible();
		}

		bool _initialized = false;
	};

	class AndroidWindowStateTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override {
			WindowSystem::Terminate();
		}

		static void PostDensity(i32 densityDPI) {
			Android::Record record;
			record.kind = Android::RecordKind::Configuration;
			record.value = densityDPI;
			Android::GetBridge().GetQueue().Post(record);
			WindowSystem::PumpEvents();
		}

		Handle<Window> _window;
	};

	class DensityListener : public Object {
	public:
		void Subscribe() {
			WindowEvents::DPIChanged.Subscribe(EventBus::GetGlobal(), Handle<DensityListener>(this), &DensityListener::OnChanged);
		}

		~DensityListener() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnChanged(const WindowDPIChangedEvent& event) {
			++published;
			scale = event.scale;
		}

		u32 published = 0;
		f32 scale = 0.0f;
	};

} // namespace

TEST_F(AndroidWindowTest, SecondWindowIsRefused) {
	const Handle<Window> first = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(first.IsValid());
	EXPECT_FALSE(WindowSystem::Create(WindowDesc{}).IsValid());
	EXPECT_EQ(WindowSystem::GetWindowCount(), 1u);
}

TEST_F(AndroidWindowTest, ResizeReportsUprightSize) {
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	const NativeWindowHandle handle = window->GetNativeHandle();
	EXPECT_EQ(handle.system, NativeWindowSystem::Android);
	ASSERT_NE(handle.window, nullptr);
	ANativeWindow* surface = static_cast<ANativeWindow*>(handle.window);
	EXPECT_EQ(window->GetClientSize(), Vec2I(ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)));
	EXPECT_GT(window->GetContentScale(), 0.0f);
	EXPECT_EQ(window->GetMonitor().bounds.size, window->GetClientSize());
	EXPECT_GT(window->GetMonitor().refreshRate, 0.0f);
}

TEST_F(AndroidWindowTest, ClipboardRoundTrips) {
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	const str previous = WindowSystem::GetClipboardText();
	ASSERT_TRUE(WindowSystem::SetClipboardText("Shalltear clipboard \xc3\xa9"));
	EXPECT_EQ(WindowSystem::GetClipboardText(), "Shalltear clipboard \xc3\xa9");
	WindowSystem::SetClipboardText(previous);
}

TEST_F(AndroidWindowStateTest, RenderSizeIsKept) {
	WindowInternal::SetRenderSize(*_window.Get(), {320, 200});
	EXPECT_EQ(WindowInternal::GetRenderSizeOverride(*_window.Get()), Vec2I(320, 200));
	WindowInternal::SetRenderSize(*_window.Get(), {0, 0});
	EXPECT_EQ(WindowInternal::GetRenderSizeOverride(*_window.Get()), Vec2I());
}

TEST_F(AndroidWindowStateTest, DensityChangePublishesDPIChanged) {
	PostDensity(160);
	DensityListener listener;
	listener.Subscribe();
	PostDensity(480);
	EXPECT_EQ(listener.published, 1u);
	EXPECT_FLOAT_EQ(listener.scale, 3.0f);
	EXPECT_FLOAT_EQ(_window->GetContentScale(), 3.0f);
	PostDensity(480);
	EXPECT_EQ(listener.published, 1u);
	PostDensity(320);
	EXPECT_EQ(listener.published, 2u);
	EXPECT_FLOAT_EQ(_window->GetContentScale(), 2.0f);
}

TEST_F(AndroidWindowTest, SurfaceLossDuringDeviceRebuild) {
	RenderSystem::Initialize();
	if (!RenderSystem::IsRenderingAvailable()) {
		RenderSystem::Terminate();
		GTEST_SKIP() << "no Vulkan device available";
	}
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	RenderSystem::RenderAll();
	RenderSystem::GetDevice()->SimulateLoss();
	WindowEvents::SurfaceChanged.Publish(EventBus::GetGlobal(), WindowSurfaceEvent{window, false});
	for (int frame = 0; frame < 4; ++frame) {
		WindowSystem::PumpEvents();
		RenderSystem::RenderAll();
	}
	EXPECT_TRUE(RenderSystem::IsRenderingAvailable());
	RenderSystem::Terminate();
}
