#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Graphics/PresentPolicy.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <vector>

#include <emscripten/html5.h>

using namespace Shalltear;

extern "C" {
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
void ShalltearTestsPostScaled(u32 kind, i32 first, i32 second, f32 axis);
void ShalltearTestsRepostSize();
void ShalltearTestsRepostFocus();
f64 ShalltearTestsSnapRate(f64 rate);
}

namespace {

	class WindowLog : public Object {
	public:
		std::vector<Vec2I> sizes;
		std::vector<f32> scales;
		std::vector<bool> focus;
		std::vector<WindowState> states;

		void Subscribe() {
			EventBus& bus = EventBus::GetGlobal();
			WindowEvents::Resized.Subscribe(bus, Handle<WindowLog>(this), &WindowLog::OnResized);
			WindowEvents::DPIChanged.Subscribe(bus, Handle<WindowLog>(this), &WindowLog::OnScale);
			WindowEvents::Focus.Subscribe(bus, Handle<WindowLog>(this), &WindowLog::OnFocus);
			WindowEvents::StateChanged.Subscribe(bus, Handle<WindowLog>(this), &WindowLog::OnState);
		}

		~WindowLog() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnResized(const WindowResizedEvent& event) { sizes.push_back(event.clientSizePx); }
		void OnScale(const WindowDPIChangedEvent& event) { scales.push_back(event.scale); }
		void OnFocus(const WindowFocusEvent& event) { focus.push_back(event.focused); }
		void OnState(const WindowStateEvent& event) { states.push_back(event.state); }
	};

	Vec2I CanvasSize() {
		int width = 0;
		int height = 0;
		emscripten_get_canvas_element_size("#canvas", &width, &height);
		return {width, height};
	}

	class WebWindowTest : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		Handle<Window> _window;

		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			ShalltearTestsRepostSize();
			_window = WindowSystem::Create(WindowDesc{});
		}

		void TearDown() override {
			ShalltearTestsRepostSize();
			ShalltearTestsRepostFocus();
			ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
			WindowSystem::PumpEvents();
			if (_window.IsValid()) {
				WindowSystem::RequestDestroy(_window);
				WindowSystem::PumpEvents();
			}
			WindowSystem::Terminate();
		}

		void PostSize(Vec2I sizePx, f32 scale) {
			ShalltearTestsPostScaled(static_cast<u32>(Web::RecordKind::Size), sizePx.x, sizePx.y, scale);
			WindowSystem::PumpEvents();
		}
	};

} // namespace

TEST_F(WebWindowTest, SecondWindowIsRefused) {
	ASSERT_TRUE(_window.IsValid());
	const NativeWindowHandle handle = _window->GetNativeHandle();
	EXPECT_EQ(handle.system, NativeWindowSystem::Web);
	ASSERT_NE(handle.window, nullptr);
	EXPECT_STREQ(static_cast<const char*>(handle.window), "#canvas");
	EXPECT_EQ(_window->GetClientSize(), CanvasSize());
	EXPECT_GT(_window->GetClientSize().x, 0);

	EXPECT_FALSE(WindowSystem::Create(WindowDesc{}).IsValid());
	EXPECT_EQ(_log.Delivered().Count("the canvas is the page's only window"), 1u);
	EXPECT_EQ(WindowSystem::GetWindowCount(), 1u);

	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	_window = WindowSystem::Create(WindowDesc{});
	EXPECT_TRUE(_window.IsValid());
}

TEST_F(WebWindowTest, SizeRecordResizesCanvasAndChain) {
	ASSERT_TRUE(_window.IsValid());
	if (!TestPlatform::PresentsFrames()) {
		GTEST_SKIP() << "this browser can't present a WebGPU canvas";
	}
	RHI::DeviceDesc desc;
	desc.headless = true;
	RHI::Device* device = RHI::Device::Create(desc);
	if (!device) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	RHI::NativeSwapChainDesc chainDesc;
	chainDesc.window = _window->GetNativeHandle();
	chainDesc.sizePx = _window->GetClientSize();
	RHI::SwapChain* chain = device->CreateSwapChainForWindow(chainDesc);
	ASSERT_NE(chain, nullptr);
	EXPECT_EQ(chain->GetSize(), _window->GetClientSize());
	EXPECT_TRUE(chain->GetFormat() == RHI::Format::BGRA8Unorm || chain->GetFormat() == RHI::Format::RGBA8Unorm);

	auto log = MakeShared<WindowLog>();
	log->Subscribe();
	const Vec2I resized{320, 200};
	PostSize(resized, _window->GetContentScale());
	EXPECT_EQ(_window->GetClientSize(), resized);
	EXPECT_EQ(CanvasSize(), resized);
	ASSERT_EQ(log->sizes.size(), 1u);
	EXPECT_EQ(log->sizes[0], resized);
	EXPECT_TRUE(log->scales.empty());
	EXPECT_EQ(WindowSystem::GetMonitors()[0].bounds.size, resized);

	chain->Recreate(log->sizes[0], true);
	RHI::CommandList& cmd = *device->BeginFrame();
	const RHI::TextureHandle image = chain->AcquireNextImage();
	ASSERT_TRUE(image.IsValid());
	EXPECT_EQ(device->GetTextureSize(image), resized);
	EXPECT_EQ(chain->GetSize(), resized);
	cmd.TransitionTexture(image, RHI::ResourceState::RenderTarget);
	RHI::RenderPassDesc::Attachment color;
	color.texture = image;
	RHI::RenderPassDesc pass;
	pass.colorAttachments = {&color, 1};
	cmd.BeginRenderPass(pass);
	cmd.EndRenderPass();
	device->EndFrame();
	chain->Present();
	RHI::SwapChain* presented[] = {chain};
	RHI::SyncFrame(presented, 1.0 / 60.0, 0);

	PostSize(resized, _window->GetContentScale());
	EXPECT_EQ(log->sizes.size(), 1u);
	device->DestroySwapChain(chain);
	RHI::Device::Destroy(device);
	EXPECT_EQ(_log.Delivered().CountAtLeast(LogLevel::Error), 0u) << _log.Delivered().Joined();
}

TEST_F(WebWindowTest, ScaleRecordReachesContentScale) {
	ASSERT_TRUE(_window.IsValid());
	auto log = MakeShared<WindowLog>();
	log->Subscribe();
	const f32 before = _window->GetContentScale();
	const f32 doubled = before * 2.0f;
	const Vec2I size = _window->GetClientSize();

	PostSize(size, doubled);
	EXPECT_FLOAT_EQ(_window->GetContentScale(), doubled);
	ASSERT_EQ(log->scales.size(), 1u);
	EXPECT_FLOAT_EQ(log->scales[0], doubled);
	EXPECT_TRUE(log->sizes.empty());
	EXPECT_FLOAT_EQ(WindowSystem::GetMonitors()[0].scale, doubled);

	ShalltearTestsRepostSize();
	WindowSystem::PumpEvents();
	EXPECT_FLOAT_EQ(_window->GetContentScale(), before);
	EXPECT_EQ(log->scales.size(), 2u);
	EXPECT_EQ(_window->GetClientSize(), size);
}

TEST_F(WebWindowTest, NewWindowTakesTheNewestSizeRecord) {
	ASSERT_TRUE(_window.IsValid());
	const f32 scale = _window->GetContentScale() * 1.5f;
	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	const u32 size = static_cast<u32>(Web::RecordKind::Size);
	ShalltearTestsPostScaled(size, 400, 200, 1.0f);
	ShalltearTestsPostScaled(size, 300, 150, scale);

	_window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(_window.IsValid());
	EXPECT_EQ(_window->GetClientSize(), Vec2I(300, 150));
	EXPECT_EQ(CanvasSize(), Vec2I(300, 150));
	EXPECT_FLOAT_EQ(_window->GetContentScale(), scale);
	auto log = MakeShared<WindowLog>();
	log->Subscribe();
	WindowSystem::PumpEvents();
	EXPECT_TRUE(log->sizes.empty());
	EXPECT_TRUE(log->scales.empty());
	EXPECT_EQ(_window->GetClientSize(), Vec2I(300, 150));
}

TEST_F(WebWindowTest, PageFocusReachesTheWindow) {
	ASSERT_TRUE(_window.IsValid());
	auto log = MakeShared<WindowLog>();
	log->Subscribe();
	const u32 focus = static_cast<u32>(Web::RecordKind::Focus);
	ShalltearTestsPostRecord(focus, 0, 0);
	WindowSystem::PumpEvents();
	log->focus.clear();

	ShalltearTestsPostRecord(focus, 1, 0);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(_window->IsFocused());
	EXPECT_EQ(WindowSystem::GetFocusedWindow(), _window);
	ShalltearTestsPostRecord(focus, 0, 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(_window->IsFocused());
	EXPECT_FALSE(WindowSystem::GetFocusedWindow().IsValid());
	EXPECT_EQ(log->focus, (std::vector<bool>{true, false}));
}

TEST_F(WebWindowTest, HiddenPageMinimizesTheWindow) {
	ASSERT_TRUE(_window.IsValid());
	auto log = MakeShared<WindowLog>();
	log->Subscribe();
	const u32 visibility = static_cast<u32>(Web::RecordKind::Visibility);
	ShalltearTestsPostRecord(visibility, 0, 0);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(_window->IsMinimized());
	EXPECT_FALSE(_window->IsVisible());
	ShalltearTestsPostRecord(visibility, 1, 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(_window->IsMinimized());
	EXPECT_TRUE(_window->IsVisible());
	EXPECT_EQ(log->states, (std::vector<WindowState>{WindowState::Minimized, WindowState::Normal}));
}

TEST(WebWindowRefreshTest, MeasuredRateSnapsToACommonRate) {
	EXPECT_EQ(ShalltearTestsSnapRate(59.94), 60.0);
	EXPECT_EQ(ShalltearTestsSnapRate(143.86), 144.0);
	EXPECT_EQ(ShalltearTestsSnapRate(119.88), 120.0);
	EXPECT_EQ(ShalltearTestsSnapRate(74.6), 75.0);
	EXPECT_EQ(ShalltearTestsSnapRate(29.97), 30.0);
	EXPECT_EQ(ShalltearTestsSnapRate(1000.0), 500.0);
}
