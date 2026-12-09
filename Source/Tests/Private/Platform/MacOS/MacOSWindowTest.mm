#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Window.h"

#import <AppKit/AppKit.h>

using namespace Shalltear;

namespace {

	// macOS virtual key codes (HIToolbox/Events.h)
	constexpr u16 MAC_VK_ANSI_V = 0x09;
	constexpr u16 MAC_VK_ANSI_Q = 0x0C;
	constexpr u16 MAC_VK_COMMAND = 0x37;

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
