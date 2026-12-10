#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>

using namespace Shalltear;

namespace {

	// macOS virtual key codes (HIToolbox/Events.h)
	constexpr u16 MAC_VK_ANSI_A = 0x00;
	constexpr u16 MAC_VK_ANSI_V = 0x09;
	constexpr u16 MAC_VK_ANSI_Q = 0x0C;
	constexpr u16 MAC_VK_COMMAND = 0x37;

	class ScopedInterpretKeyEventsSpy {
	public:
		explicit ScopedInterpretKeyEventsSpy(NSView* target) {
			_method = class_getInstanceMethod([target class], @selector(interpretKeyEvents:));
			_original = method_getImplementation(_method);
			const void* expected = (__bridge const void*)target;
			u32* countPtr = &_count;
			IMP orig = _original;
			_replacement = imp_implementationWithBlock(^(id selfObj, NSArray<NSEvent*>* events) {
			  if ((__bridge const void*)selfObj == expected) {
				  ++(*countPtr);
			  }
			  reinterpret_cast<void (*)(id, SEL, NSArray<NSEvent*>*)>(orig)(selfObj, @selector(interpretKeyEvents:), events);
			});
			method_setImplementation(_method, _replacement);
		}

		~ScopedInterpretKeyEventsSpy() {
			if (_method && _original) {
				method_setImplementation(_method, _original);
			}
			if (_replacement) {
				imp_removeBlock(_replacement);
			}
		}

		ScopedInterpretKeyEventsSpy(const ScopedInterpretKeyEventsSpy&) = delete;
		ScopedInterpretKeyEventsSpy& operator=(const ScopedInterpretKeyEventsSpy&) = delete;

		u32 Count() const { return _count; }
	private:
		Method _method = nullptr;
		IMP _original = nullptr;
		IMP _replacement = nullptr;
		u32 _count = 0;
	};

	class ScopedCursorRectInvalidationSpy {
	public:
		explicit ScopedCursorRectInvalidationSpy(NSWindow* target) {
			_method = class_getInstanceMethod([target class], @selector(invalidateCursorRectsForView:));
			_original = method_getImplementation(_method);
			const void* expected = (__bridge const void*)target;
			u32* countPtr = &_count;
			IMP orig = _original;
			_replacement = imp_implementationWithBlock(^(id selfObj, NSView* view) {
			  if ((__bridge const void*)selfObj == expected) {
				  ++(*countPtr);
			  }
			  reinterpret_cast<void (*)(id, SEL, NSView*)>(orig)(selfObj, @selector(invalidateCursorRectsForView:), view);
			});
			method_setImplementation(_method, _replacement);
		}

		~ScopedCursorRectInvalidationSpy() {
			if (_method && _original) {
				method_setImplementation(_method, _original);
			}
			if (_replacement) {
				imp_removeBlock(_replacement);
			}
		}

		ScopedCursorRectInvalidationSpy(const ScopedCursorRectInvalidationSpy&) = delete;
		ScopedCursorRectInvalidationSpy& operator=(const ScopedCursorRectInvalidationSpy&) = delete;

		u32 Count() const { return _count; }
	private:
		Method _method = nullptr;
		IMP _original = nullptr;
		IMP _replacement = nullptr;
		u32 _count = 0;
	};

	struct ScopedUISystem {
		ScopedUISystem() { UISystem::Initialize(); }
		~ScopedUISystem() { UISystem::Terminate(); }
		ScopedUISystem(const ScopedUISystem&) = delete;
		ScopedUISystem& operator=(const ScopedUISystem&) = delete;
	};

	UI::ElementHandle MakeFocusedTextInput(UI::Context& ctx) {
		UI::ElementHandle input = ctx.CreateElement();
		ctx.AppendChild(ctx.GetRoot(), input);
		ctx.SetText(input, Shalltear::Handle<FontAsset>{}, 14.0f, Color::White(), "");
		ctx.SetTextInput(input, true);
		ctx.Update();
		ctx.SetFocus(input);
		return input;
	}

	NSEvent* MakeKeyDownEvent(NSWindow* nsWindow, u16 keyCode, NSString* chars, BOOL repeat = NO,
							  NSEventModifierFlags mods = 0) {
		return [NSEvent keyEventWithType:NSEventTypeKeyDown
								location:NSZeroPoint
						   modifierFlags:mods
							   timestamp:0
							windowNumber:nsWindow.windowNumber
								 context:nil
							  characters:chars
			 charactersIgnoringModifiers:chars
							   isARepeat:repeat
								 keyCode:keyCode];
	}

	class MacOSWindowTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!TestPlatform::HasDisplay()) {
				GTEST_SKIP() << "no display in this process";
			}
			WindowSystem::Initialize();
			WindowDesc desc;
			desc.title = "MacOSWindowTest";
			desc.clientSize = {320, 240};
			desc.flags = WindowFlags::Hidden;
			_window = WindowSystem::Create(desc);
			ASSERT_TRUE(_window.IsValid());
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			_window = {};
			WindowSystem::Terminate();
		}

		NSWindow* NativeWindow() const {
			const NativeWindowHandle native = _window->GetNativeHandle();
			if (native.system != NativeWindowSystem::Cocoa || !native.display) {
				return nil;
			}
			return (__bridge NSWindow*)native.display;
		}

		NSView* ContentView() const {
			NSWindow* nsWindow = NativeWindow();
			return nsWindow ? nsWindow.contentView : nil;
		}

		Shalltear::Handle<Window> _window;
	};

} // anonymous namespace

TEST_F(MacOSWindowTest, CommandKeyEquivalentDispatchesAndReleasesOnCommandUp) {
	@autoreleasepool {
		NSView* view = ContentView();
		NSWindow* nsWindow = NativeWindow();
		ASSERT_NE(view, nil);
		ASSERT_NE(nsWindow, nil);

		NSEvent* cmdV = [NSEvent keyEventWithType:NSEventTypeKeyDown
										 location:NSZeroPoint
									modifierFlags:NSEventModifierFlagCommand
										timestamp:0
									 windowNumber:nsWindow.windowNumber
										  context:nil
									   characters:@"v"
					  charactersIgnoringModifiers:@"v"
										isARepeat:NO
										  keyCode:MAC_VK_ANSI_V];
		ASSERT_NE(cmdV, nil);

		EXPECT_TRUE([view performKeyEquivalent:cmdV]);
		EXPECT_TRUE(Input::IsKeyDown(Key::V));
		EXPECT_TRUE(Input::WasKeyPressed(Key::V));

		bool sawCmdV = false;
		for (const InputEvent& ev : Input::GetFrameEvents()) {
			if (ev.type == InputEventType::KeyDown && ev.key == Key::V && HasFlag(ev.mods, KeyMod::Super)) {
				sawCmdV = true;
			}
		}
		EXPECT_TRUE(sawCmdV);

		// AppKit omits keyUp: for keys pressed with Command held; releasing Command must release V
		NSEvent* cmdUp = [NSEvent keyEventWithType:NSEventTypeFlagsChanged
										  location:NSZeroPoint
									 modifierFlags:0
										 timestamp:0
									  windowNumber:nsWindow.windowNumber
										   context:nil
										characters:@""
					   charactersIgnoringModifiers:@""
										 isARepeat:NO
										   keyCode:MAC_VK_COMMAND];
		ASSERT_NE(cmdUp, nil);
		[view flagsChanged:cmdUp];

		EXPECT_FALSE(Input::IsKeyDown(Key::V));
		EXPECT_TRUE(Input::WasKeyReleased(Key::V));
	}
}

TEST_F(MacOSWindowTest, CommandQPassesThroughToApplicationMenu) {
	@autoreleasepool {
		NSView* view = ContentView();
		NSWindow* nsWindow = NativeWindow();
		ASSERT_NE(view, nil);
		ASSERT_NE(nsWindow, nil);

		NSEvent* cmdQ = [NSEvent keyEventWithType:NSEventTypeKeyDown
										 location:NSZeroPoint
									modifierFlags:NSEventModifierFlagCommand
										timestamp:0
									 windowNumber:nsWindow.windowNumber
										  context:nil
									   characters:@"q"
					  charactersIgnoringModifiers:@"q"
										isARepeat:NO
										  keyCode:MAC_VK_ANSI_Q];
		ASSERT_NE(cmdQ, nil);

		EXPECT_FALSE([view performKeyEquivalent:cmdQ]);
		EXPECT_FALSE(Input::IsKeyDown(Key::Q));
	}
}

TEST_F(MacOSWindowTest, ApplicationInitDisablesPressAndHoldDefault) {
	@autoreleasepool {
		NSDictionary<NSString*, id>* registered = [[NSUserDefaults standardUserDefaults] volatileDomainForName:NSRegistrationDomain];
		id value = registered[@"ApplePressAndHoldEnabled"];
		ASSERT_NE(value, nil);
		EXPECT_FALSE([value boolValue]);
	}
}

TEST_F(MacOSWindowTest, KeyDownBypassesInterpretKeyEventsWithoutFocusedTextInput) {
	@autoreleasepool {
		NSView* view = ContentView();
		NSWindow* nsWindow = NativeWindow();
		ASSERT_NE(view, nil);
		ASSERT_NE(nsWindow, nil);
		ASSERT_TRUE([view conformsToProtocol:@protocol(NSTextInputClient)]);

		id<NSTextInputClient> client = static_cast<id<NSTextInputClient>>(view);
		[client setMarkedText:@"a" selectedRange:NSMakeRange(0, 1) replacementRange:NSMakeRange(NSNotFound, 0)];
		ASSERT_TRUE([client hasMarkedText]);

		ScopedInterpretKeyEventsSpy spy(view);
		NSEvent* initialA = MakeKeyDownEvent(nsWindow, MAC_VK_ANSI_A, @"a", NO);
		NSEvent* repeatA = MakeKeyDownEvent(nsWindow, MAC_VK_ANSI_A, @"a", YES);
		ASSERT_NE(initialA, nil);
		ASSERT_NE(repeatA, nil);

		[view keyDown:initialA];
		[view keyDown:repeatA];

		EXPECT_EQ(spy.Count(), 0u);
		EXPECT_FALSE([client hasMarkedText]);
		EXPECT_TRUE(Input::IsKeyDown(Key::A));

		u32 initialDownCount = 0;
		u32 repeatDownCount = 0;
		u32 textACount = 0;
		for (const InputEvent& ev : Input::GetFrameEvents()) {
			if (ev.type == InputEventType::KeyDown && ev.key == Key::A) {
				if (ev.repeat) {
					++repeatDownCount;
				} else {
					++initialDownCount;
				}
			}
			if (ev.type == InputEventType::Text && ev.codepoint == U'a') {
				++textACount;
			}
		}
		EXPECT_EQ(initialDownCount, 1u);
		EXPECT_EQ(repeatDownCount, 1u);
		EXPECT_EQ(textACount, 2u);
	}
}

TEST_F(MacOSWindowTest, KeyDownUsesInterpretKeyEventsOnlyWhileTextInputFocused) {
	@autoreleasepool {
		NSView* view = ContentView();
		NSWindow* nsWindow = NativeWindow();
		ASSERT_NE(view, nil);
		ASSERT_NE(nsWindow, nil);

		ScopedUISystem uiScope;
		UI::Context* windowCtx = UISystem::CreateContext(_window);
		ASSERT_NE(windowCtx, nullptr);

		ScopedInterpretKeyEventsSpy spy(view);
		NSEvent* keyA = MakeKeyDownEvent(nsWindow, MAC_VK_ANSI_A, @"a", NO);
		NSEvent* repeatA = MakeKeyDownEvent(nsWindow, MAC_VK_ANSI_A, @"a", YES);
		ASSERT_NE(keyA, nil);
		ASSERT_NE(repeatA, nil);

		// window UI text input focused -> interpretKeyEvents: runs
		MakeFocusedTextInput(*windowCtx);
		ASSERT_TRUE(UISystem::WantsKeyboard(_window));
		[view keyDown:keyA];
		EXPECT_EQ(spy.Count(), 1u);

		// blur window UI text input -> interpretKeyEvents: bypassed
		windowCtx->SetFocus({});
		ASSERT_FALSE(UISystem::WantsKeyboard(_window));
		[view keyDown:repeatA];
		EXPECT_EQ(spy.Count(), 1u);

		// texture-targeted screen surface text input (Runtime View HUD) -> interpretKeyEvents: runs
		UIScreenDesc screen;
		screen.target = UIScreenDesc::Target::Texture;
		screen.sizePx = {320, 240};
		UISystem::SetScreen(screen);
		const UISurfaceId surface = UISystem::CreateScreenSurface({});
		UI::Context* screenCtx = UISystem::GetSurfaceContext(surface);
		ASSERT_NE(screenCtx, nullptr);
		MakeFocusedTextInput(*screenCtx);
		ASSERT_TRUE(screenCtx->WantsKeyboard());

		[view keyDown:keyA];
		EXPECT_EQ(spy.Count(), 2u);

		screenCtx->SetFocus({});
		[view keyDown:repeatA];
		EXPECT_EQ(spy.Count(), 2u);

		UISystem::DestroySurface(surface);
	}
}

TEST_F(MacOSWindowTest, SetCursorSkipsRedundantCursorRectInvalidation) {
	@autoreleasepool {
		NSWindow* nsWindow = NativeWindow();
		ASSERT_NE(nsWindow, nil);

		ScopedCursorRectInvalidationSpy spy(nsWindow);

		// window starts with Arrow -> repeating Arrow must not invalidate cursor rects
		_window->SetCursor(SystemCursor::Arrow);
		_window->SetCursor(SystemCursor::Arrow);
		EXPECT_EQ(spy.Count(), 0u);

		_window->SetCursor(SystemCursor::IBeam);
		EXPECT_EQ(spy.Count(), 1u);

		for (u32 i = 0; i < 16; ++i) {
			_window->SetCursor(SystemCursor::IBeam);
		}
		EXPECT_EQ(spy.Count(), 1u);

		_window->SetCursor(SystemCursor::Hand);
		EXPECT_EQ(spy.Count(), 2u);
	}
}

TEST_F(MacOSWindowTest, MonitorRefreshRateReportsScreenMaximum) {
	@autoreleasepool {
		const MonitorInfo monitor = _window->GetMonitor();
		EXPECT_GE(monitor.refreshRate, 24.0f);
		if (@available(macOS 12.0, *)) {
			NSScreen* primary = [NSScreen screens].firstObject;
			if (primary && primary.maximumFramesPerSecond > 1) {
				const auto monitors = WindowSystem::GetMonitors();
				ASSERT_FALSE(monitors.empty());
				EXPECT_NEAR(monitors[0].refreshRate, static_cast<f32>(primary.maximumFramesPerSecond), 1.5f);
			}
		}
	}
}

TEST_F(MacOSWindowTest, MetalSwapChainTogglesDisplaySyncAndOpacityWithVSync) {
	@autoreleasepool {
		const NativeWindowHandle native = _window->GetNativeHandle();
		ASSERT_EQ(native.system, NativeWindowSystem::Cocoa);
		ASSERT_NE(native.window, nullptr);
		CAMetalLayer* layer = (__bridge CAMetalLayer*)native.window;

		RHI::DeviceDesc deviceDesc;
		RHI::Device* device = RHI::Device::Create(deviceDesc);
		ASSERT_NE(device, nullptr);

		RHI::NativeSwapChainDesc swapDesc;
		swapDesc.window = native;
		swapDesc.sizePx = _window->GetClientSize();
		swapDesc.vsync = true;
		RHI::SwapChain* swapChain = device->CreateSwapChainForWindow(swapDesc);
		ASSERT_NE(swapChain, nullptr);
		EXPECT_TRUE(layer.displaySyncEnabled);
		EXPECT_TRUE(layer.opaque);

		swapChain->Recreate(swapDesc.sizePx, false);
		EXPECT_FALSE(layer.displaySyncEnabled);
		EXPECT_FALSE(layer.opaque);

		swapChain->Recreate(swapDesc.sizePx, true);
		EXPECT_TRUE(layer.displaySyncEnabled);
		EXPECT_TRUE(layer.opaque);

		device->DestroySwapChain(swapChain);
		device->WaitIdle();
		RHI::Device::Destroy(device);
	}
}

TEST(MetalMemorylessTest, MemorylessMultisampleTextureSkipsDeviceMemoryAllocation) {
	@autoreleasepool {
		RHI::DeviceDesc desc;
		desc.headless = true;
		RHI::Device* device = RHI::Device::Create(desc);
		ASSERT_NE(device, nullptr);
		if (device->GetSelectedAdapter().discrete) {
			RHI::Device::Destroy(device);
			GTEST_SKIP() << "unified-memory Apple GPU required";
		}

		const RHI::VideoMemoryInfo before = device->GetVideoMemoryInfo();
		RHI::TextureDesc msaaDesc;
		msaaDesc.size = {2048, 2048};
		msaaDesc.format = RHI::Format::RGBA16Float;
		msaaDesc.usage = RHI::TextureUsage::RenderTarget;
		msaaDesc.samples = 4;
		msaaDesc.memoryless = true;
		RHI::TextureHandle tex = device->CreateTextureResource(msaaDesc);
		ASSERT_TRUE(tex.IsValid());

		const RHI::VideoMemoryInfo after = device->GetVideoMemoryInfo();
		if (before.budgetBytes > 0 && after.usedBytes >= before.usedBytes) {
			EXPECT_LT(after.usedBytes - before.usedBytes, 4ull * 1024ull * 1024ull);
		}

		device->DestroyResource(tex);
		for (u32 i = 0; i < 2; ++i) {
			device->BeginFrame();
			device->EndFrame();
		}
		device->WaitIdle();
		RHI::Device::Destroy(device);
	}
}

namespace {

	NSEvent* MakeMouseEvent(NSWindow* nsWindow, NSEventType type, NSPoint windowPt) {
		return [NSEvent mouseEventWithType:type
								  location:windowPt
							 modifierFlags:0
								 timestamp:0
							  windowNumber:nsWindow.windowNumber
								   context:nil
							   eventNumber:0
								clickCount:1
								  pressure:1.0f];
	}

} // anonymous namespace

TEST_F(MacOSWindowTest, BorderlessResizableWindowDragsEdgesAndClampsMinSize) {
	@autoreleasepool {
		WindowDesc desc;
		desc.title = "FloatingPanel";
		desc.clientSize = {400, 300};
		desc.minClientSize = {200, 150};
		desc.flags = WindowFlags::Hidden | WindowFlags::Borderless | WindowFlags::Resizable | WindowFlags::NoMaximize;
		Shalltear::Handle<Window> floating = WindowSystem::Create(desc);
		ASSERT_TRUE(floating.IsValid());

		const NativeWindowHandle native = floating->GetNativeHandle();
		ASSERT_EQ(native.system, NativeWindowSystem::Cocoa);
		NSWindow* nsWindow = (__bridge NSWindow*)native.display;
		ASSERT_NE(nsWindow, nil);
		NSView* view = nsWindow.contentView;
		ASSERT_NE(view, nil);

		const f32 scale = floating->GetContentScale();
		const NSRect initialFrame = nsWindow.frame;
		const Vec2I initialSize = floating->GetClientSize();

		// drag bottom-right corner outward (+80pt right, -60pt down in Cocoa coords)
		const NSPoint bottomRightStart = NSMakePoint(initialFrame.size.width - 2.0, 2.0);
		[view mouseDown:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDown, bottomRightStart)];
		[view mouseDragged:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDragged,
										  NSMakePoint(bottomRightStart.x + 80.0, bottomRightStart.y - 60.0))];
		[view mouseUp:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseUp,
									 NSMakePoint(bottomRightStart.x + 80.0, bottomRightStart.y - 60.0))];

		const Vec2I afterBottomRight = floating->GetClientSize();
		EXPECT_NEAR(afterBottomRight.x, initialSize.x + static_cast<i32>(std::lround(80.0 * scale)), 2);
		EXPECT_NEAR(afterBottomRight.y, initialSize.y + static_cast<i32>(std::lround(60.0 * scale)), 2);
		EXPECT_NEAR(nsWindow.frame.origin.x, initialFrame.origin.x, 1.0);
		EXPECT_NEAR(NSMaxY(nsWindow.frame), NSMaxY(initialFrame), 1.0);

		// borderless resize must not leak mouse button clicks to UI/gameplay
		for (const InputEvent& ev : Input::GetFrameEvents()) {
			EXPECT_NE(ev.type, InputEventType::MouseDown);
			EXPECT_NE(ev.type, InputEventType::MouseUp);
		}

		// drag top-left corner outward (-40pt left, +30pt up in Cocoa coords) while keeping bottom-right anchored
		const NSRect beforeTopLeft = nsWindow.frame;
		const NSPoint topLeftStart = NSMakePoint(2.0, beforeTopLeft.size.height - 2.0);
		[view mouseDown:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDown, topLeftStart)];
		[view mouseDragged:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDragged,
										  NSMakePoint(topLeftStart.x - 40.0, topLeftStart.y + 30.0))];
		[view mouseUp:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseUp,
									 NSMakePoint(topLeftStart.x - 40.0, topLeftStart.y + 30.0))];

		EXPECT_NEAR(nsWindow.frame.size.width, beforeTopLeft.size.width + 40.0, 1.0);
		EXPECT_NEAR(nsWindow.frame.size.height, beforeTopLeft.size.height + 30.0, 1.0);
		EXPECT_NEAR(NSMaxX(nsWindow.frame), NSMaxX(beforeTopLeft), 1.0);
		EXPECT_NEAR(nsWindow.frame.origin.y, beforeTopLeft.origin.y, 1.0);

		// drag left edge far right past minClientSize; width clamps and right edge stays anchored
		const NSRect beforeClamp = nsWindow.frame;
		const NSPoint leftStart = NSMakePoint(2.0, beforeClamp.size.height * 0.5);
		[view mouseDown:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDown, leftStart)];
		[view mouseDragged:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseDragged, NSMakePoint(leftStart.x + 1000.0, leftStart.y))];
		[view mouseUp:MakeMouseEvent(nsWindow, NSEventTypeLeftMouseUp, NSMakePoint(leftStart.x + 1000.0, leftStart.y))];

		EXPECT_NEAR(floating->GetClientSize().x, desc.minClientSize.x, 2);
		EXPECT_NEAR(NSMaxX(nsWindow.frame), NSMaxX(beforeClamp), 1.0);

		WindowSystem::RequestDestroy(floating);
		WindowSystem::PumpEvents();
	}
}

TEST_F(MacOSWindowTest, BorderlessResizeRespectsContentHitTestAndNonResizableFlag) {
	@autoreleasepool {
		WindowDesc contentDesc;
		contentDesc.title = "EdgeContent";
		contentDesc.clientSize = {320, 240};
		contentDesc.flags = WindowFlags::Hidden | WindowFlags::Borderless | WindowFlags::Resizable;
		Shalltear::Handle<Window> contentWin = WindowSystem::Create(contentDesc);
		ASSERT_TRUE(contentWin.IsValid());
		contentWin->SetHitTestCallback(
			[](Window&, Vec2I, void*) { return HitTestResult::Content; }, nullptr);

		NSWindow* contentNS = (__bridge NSWindow*)contentWin->GetNativeHandle().display;
		NSView* contentView = contentNS.contentView;
		const Vec2I beforeContent = contentWin->GetClientSize();
		const NSPoint rightEdge = NSMakePoint(contentNS.frame.size.width - 2.0, contentNS.frame.size.height * 0.5);
		[contentView mouseDown:MakeMouseEvent(contentNS, NSEventTypeLeftMouseDown, rightEdge)];
		[contentView mouseDragged:MakeMouseEvent(contentNS, NSEventTypeLeftMouseDragged, NSMakePoint(rightEdge.x + 50.0, rightEdge.y))];
		[contentView mouseUp:MakeMouseEvent(contentNS, NSEventTypeLeftMouseUp, NSMakePoint(rightEdge.x + 50.0, rightEdge.y))];

		EXPECT_EQ(contentWin->GetClientSize(), beforeContent);
		bool sawMouseDown = false;
		for (const InputEvent& ev : Input::GetFrameEvents()) {
			if (ev.type == InputEventType::MouseDown) {
				sawMouseDown = true;
			}
		}
		EXPECT_TRUE(sawMouseDown);
		WindowSystem::RequestDestroy(contentWin);
		WindowSystem::PumpEvents();

		WindowDesc fixedDesc;
		fixedDesc.title = "FixedBorderless";
		fixedDesc.clientSize = {320, 240};
		fixedDesc.flags = WindowFlags::Hidden | WindowFlags::Borderless;
		Shalltear::Handle<Window> fixedWin = WindowSystem::Create(fixedDesc);
		ASSERT_TRUE(fixedWin.IsValid());

		NSWindow* fixedNS = (__bridge NSWindow*)fixedWin->GetNativeHandle().display;
		NSView* fixedView = fixedNS.contentView;
		const Vec2I beforeFixed = fixedWin->GetClientSize();
		const NSPoint fixedRight = NSMakePoint(fixedNS.frame.size.width - 2.0, fixedNS.frame.size.height * 0.5);
		[fixedView mouseDown:MakeMouseEvent(fixedNS, NSEventTypeLeftMouseDown, fixedRight)];
		[fixedView mouseDragged:MakeMouseEvent(fixedNS, NSEventTypeLeftMouseDragged, NSMakePoint(fixedRight.x + 50.0, fixedRight.y))];
		[fixedView mouseUp:MakeMouseEvent(fixedNS, NSEventTypeLeftMouseUp, NSMakePoint(fixedRight.x + 50.0, fixedRight.y))];

		EXPECT_EQ(fixedWin->GetClientSize(), beforeFixed);
		WindowSystem::RequestDestroy(fixedWin);
		WindowSystem::PumpEvents();
	}
}

TEST_F(MacOSWindowTest, VisibleFullscreenWindowHidesDockAndMenuBar) {
	@autoreleasepool {
		const NSApplicationPresentationOptions expectedFullscreen =
			NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;
		EXPECT_EQ([NSApp presentationOptions], NSApplicationPresentationDefault);

		WindowDesc desc;
		desc.title = "FullscreenPresentation";
		desc.clientSize = {640, 480};
		desc.flags = WindowFlags::Hidden | WindowFlags::Resizable;
		Shalltear::Handle<Window> fullscreenWin = WindowSystem::Create(desc);
		ASSERT_TRUE(fullscreenWin.IsValid());

		WindowPlacement placement = fullscreenWin->GetPlacement();
		placement.state = WindowState::Fullscreen;
		fullscreenWin->SetPlacement(placement);
		WindowSystem::PumpEvents();
		// hidden fullscreen windows must not hide the desktop Dock or menu bar
		EXPECT_EQ([NSApp presentationOptions], NSApplicationPresentationDefault);

		fullscreenWin->Show();
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], expectedFullscreen);

		fullscreenWin->Hide();
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], NSApplicationPresentationDefault);

		fullscreenWin->Show();
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], expectedFullscreen);

		placement.state = WindowState::Normal;
		fullscreenWin->SetPlacement(placement);
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], NSApplicationPresentationDefault);

		placement.state = WindowState::Fullscreen;
		fullscreenWin->SetPlacement(placement);
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], expectedFullscreen);

		WindowSystem::RequestDestroy(fullscreenWin);
		WindowSystem::PumpEvents();
		EXPECT_EQ([NSApp presentationOptions], NSApplicationPresentationDefault);
	}
}

TEST_F(MacOSWindowTest, FullscreenWindowOnNotchedDisplaySitsBelowNotchWithBlackBackdrop) {
	@autoreleasepool {
		WindowDesc desc;
		desc.title = "NotchFullscreen";
		desc.clientSize = {640, 480};
		desc.flags = WindowFlags::Hidden | WindowFlags::Resizable;
		Shalltear::Handle<Window> fullscreenWin = WindowSystem::Create(desc);
		ASSERT_TRUE(fullscreenWin.IsValid());

		NSWindow* nsWindow = (__bridge NSWindow*)fullscreenWin->GetNativeHandle().display;
		ASSERT_NE(nsWindow, nil);
		NSScreen* screen = nsWindow.screen ? nsWindow.screen : [NSScreen screens].firstObject;
		ASSERT_NE(screen, nil);
		CGFloat safeTop = 0.0;
		if (@available(macOS 12.0, *)) {
			safeTop = screen.safeAreaInsets.top;
		}

		const MonitorInfo monitor = fullscreenWin->GetMonitor();
		WindowPlacement placement = fullscreenWin->GetPlacement();
		placement.state = WindowState::Fullscreen;
		fullscreenWin->SetPlacement(placement);
		fullscreenWin->Show();
		WindowSystem::PumpEvents();

		EXPECT_EQ(fullscreenWin->GetRect().position, monitor.bounds.position);
		EXPECT_EQ(fullscreenWin->GetClientSize(), monitor.bounds.size);

		const NSRect winFrame = nsWindow.frame;
		const NSRect screenFrame = screen.frame;
		if (safeTop > 0.0) {
			// fullscreen window sits strictly below the camera notch with a black backdrop covering the notch strip
			EXPECT_LE(NSMaxY(winFrame), NSMaxY(screenFrame) - safeTop + 1.0);
			ASSERT_EQ(nsWindow.childWindows.count, 1u);
			NSWindow* backdrop = nsWindow.childWindows.firstObject;
			EXPECT_TRUE(backdrop.ignoresMouseEvents);
			EXPECT_NEAR(backdrop.frame.origin.y, NSMaxY(winFrame), 1.0);
			EXPECT_NEAR(NSMaxY(backdrop.frame), NSMaxY(screenFrame), 1.0);
			EXPECT_NEAR(backdrop.frame.size.width, screenFrame.size.width, 1.0);
		} else {
			EXPECT_EQ(nsWindow.childWindows.count, 0u);
		}

		placement.state = WindowState::Normal;
		fullscreenWin->SetPlacement(placement);
		WindowSystem::PumpEvents();
		EXPECT_EQ(nsWindow.childWindows.count, 0u);

		WindowSystem::RequestDestroy(fullscreenWin);
		WindowSystem::PumpEvents();
	}
}
