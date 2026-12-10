#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include "Input/InputInternal.h"
#include "Platform/Posix/PosixSleep.h"
#include "Window/CursorWrap.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <dispatch/dispatch.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <vector>

@interface ShalltearAppDelegate : NSObject <NSApplicationDelegate> {
	NSMutableArray<NSEvent*>* _syntheticEvents;
	BOOL _waiting;
}
- (void)shalltearPostSyntheticEvent:(NSEvent*)event;
- (NSArray<NSEvent*>*)shalltearDrainSyntheticEvents;
- (BOOL)shalltearHasSyntheticEvents;
- (void)shalltearClearSyntheticEvents;
- (void)shalltearSetWaiting:(BOOL)waiting;
@end

namespace Shalltear::MacOS {

	namespace {

		bool _appInitialized = false;
		id _activityToken = nil;
		dispatch_queue_t _waitTimerQueue = nil;
		u64 _waitGeneration = 0;
		ShalltearAppDelegate* _appDelegate = nil;
		id _screenObserver = nil;
		id _deactivateObserver = nil;
		volatile sig_atomic_t _sigtermRequested = 0;
		struct sigaction _prevSigterm{};
		bool _sigtermInstalled = false;

		void OnSigTerm(int) {
			_sigtermRequested = 1;
		}

		constexpr u64 DEV_LSHIFT_MASK = 0x00000002ull;
		constexpr u64 DEV_RSHIFT_MASK = 0x00000004ull;
		constexpr u64 DEV_LCTRL_MASK = 0x00000001ull;
		constexpr u64 DEV_RCTRL_MASK = 0x00002000ull;
		constexpr u64 DEV_LALT_MASK = 0x00000020ull;
		constexpr u64 DEV_RALT_MASK = 0x00000040ull;
		constexpr u64 DEV_LCMD_MASK = 0x00000008ull;
		constexpr u64 DEV_RCMD_MASK = 0x00000010ull;

	} // anonymous namespace

	bool CanPublish(const Window::Impl& impl) {
		return impl.constructed && !impl.destroying;
	}

	Vec2I ClientPxFromEventPoint(Window::Impl& impl, NSPoint windowPt) {
		if (!impl.view) {
			return {0, 0};
		}
		const NSPoint viewPt = [impl.view convertPoint:windowPt fromView:nil];
		const CGFloat h = impl.view.bounds.size.height;
		const f32 scale = impl.scale > 0.0f ? impl.scale : 1.0f;
		const i32 xPx = static_cast<i32>(std::lround(viewPt.x * scale));
		const i32 yPx = static_cast<i32>(std::lround((h - viewPt.y) * scale));
		return {xPx, yPx};
	}

	Window::Impl* ResolveWindowByNumber(NSInteger windowNumber) {
		WindowInternal::SystemState& state = WindowInternal::GetState();
		for (Window* window : state.windows) {
			if (!window) {
				continue;
			}
			Window::Impl* impl = WindowInternalAccess::GetImpl(*window);
			if (impl && impl->nsWindow && impl->nsWindow.windowNumber == windowNumber) {
				return impl;
			}
		}
		return nullptr;
	}

	bool ModifierDownFromDeviceMask(Key key, u64 flags) {
		switch (key) {
		case Key::LeftShift:
			return (flags & DEV_LSHIFT_MASK) != 0;
		case Key::RightShift:
			return (flags & DEV_RSHIFT_MASK) != 0;
		case Key::LeftCtrl:
			return (flags & DEV_LCTRL_MASK) != 0;
		case Key::RightCtrl:
			return (flags & DEV_RCTRL_MASK) != 0;
		case Key::LeftAlt:
			return (flags & DEV_LALT_MASK) != 0;
		case Key::RightAlt:
			return (flags & DEV_RALT_MASK) != 0;
		case Key::LeftSuper:
			return (flags & DEV_LCMD_MASK) != 0;
		case Key::RightSuper:
			return (flags & DEV_RCMD_MASK) != 0;
		case Key::CapsLock:
			return (flags & NSEventModifierFlagCapsLock) != 0;
		default:
			return false;
		}
	}

	MouseButton MouseButtonFromNumber(NSInteger buttonNumber) {
		switch (buttonNumber) {
		case 0:
			return MouseButton::Left;
		case 1:
			return MouseButton::Right;
		case 2:
			return MouseButton::Middle;
		case 3:
			return MouseButton::X1;
		case 4:
			return MouseButton::X2;
		default:
			return MouseButton::Count;
		}
	}

	namespace {
		Vec2I ScreenPxFromClientPx(const Window::Impl& impl, Vec2I clientPx) {
			if (const Window* window = impl.self.Get()) {
				return window->ClientToScreen(clientPx);
			}
			return {impl.position.x + clientPx.x, impl.position.y + clientPx.y};
		}

		Window::Impl* ResolveWindowById(u64 windowId) {
			if (Window* window = static_cast<Window*>(ObjectRegistry::Resolve(windowId))) {
				return WindowInternalAccess::GetImpl(*window);
			}
			return nullptr;
		}

		void DispatchCloseToAllWindows() {
			WindowInternal::SystemState& state = WindowInternal::GetState();
			std::vector<u64> ids;
			ids.reserve(state.windows.size());
			for (Window* window : state.windows) {
				if (window) {
					ids.push_back(window->GetInstanceId());
				}
			}
			for (u64 id : ids) {
				if (Window::Impl* impl = ResolveWindowById(id)) {
					DispatchCloseRequest(*impl);
				}
			}
		}

		void SetCursorHidden(Window::Impl& impl, bool hidden) {
			if (impl.cursorHiddenByMode == hidden) {
				return;
			}
			impl.cursorHiddenByMode = hidden;
			if (hidden) {
				[NSCursor hide];
			} else {
				[NSCursor unhide];
			}
		}

		void SetMouseDisassociated(Window::Impl& impl, bool disassociated) {
			if (impl.mouseDisassociated == disassociated) {
				return;
			}
			impl.mouseDisassociated = disassociated;
			CGAssociateMouseAndMouseCursorPosition(disassociated ? FALSE : TRUE);
			InputInternal::SetRawDeltaActive(disassociated);
		}

		bool HandleSyntheticEvent(NSEvent* event) {
			if (event.type != NSEventTypeApplicationDefined) {
				return false;
			}
			const auto subtype = static_cast<SyntheticEventSubtype>(event.subtype);
			const NSInteger d1 = event.data1;
			const NSInteger d2 = event.data2;
			switch (subtype) {
			case SyntheticEventSubtype::Wake:
			case SyntheticEventSubtype::WaitTimeout:
				return true;
			case SyntheticEventSubtype::Close:
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					DispatchCloseRequest(*impl);
				}
				return true;
			case SyntheticEventSubtype::Focus:
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					HandleWindowFocusChange(*impl, d2 != 0);
				}
				return true;
			case SyntheticEventSubtype::FocusMove: {
				Window::Impl* from = ResolveWindowById(static_cast<u64>(d1));
				Window::Impl* to = ResolveWindowById(static_cast<u64>(d2));
				if (from && to && from != to) {
					WindowInternal::SystemState& state = WindowInternal::GetState();
					if (from->focused) {
						from->focused = false;
						if (CanPublish(*from)) {
							WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{from->self, false});
						}
					}
					to->focused = true;
					state.focused = to->self;
					if (CanPublish(*to)) {
						WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{to->self, true});
					}
				}
				return true;
			}
			case SyntheticEventSubtype::Key: {
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					const u32 packed = static_cast<u32>(d2);
					const Key key = static_cast<Key>(packed & 0xFFFFu);
					const bool down = (packed & (1u << 16)) != 0;
					const bool repeat = (packed & (1u << 17)) != 0;
					const KeyMod mods = InputInternal::CurrentMods();
					DispatchKey(*impl, key, ScancodeFromKey(key), down, repeat, mods);
				}
				return true;
			}
			case SyntheticEventSubtype::Text: {
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					const char32_t codepoint = static_cast<char32_t>(static_cast<u32>(d2));
					DispatchCodepoint(*impl, codepoint, InputInternal::CurrentMods());
				}
				return true;
			}
			case SyntheticEventSubtype::MouseMove: {
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					const i32 x = static_cast<i16>(static_cast<u32>(d2) & 0xFFFFu);
					const i32 y = static_cast<i16>((static_cast<u32>(d2) >> 16) & 0xFFFFu);
					DispatchMouseMove(*impl, {x, y}, {0.0f, 0.0f}, InputInternal::CurrentMods());
				}
				return true;
			}
			case SyntheticEventSubtype::MouseButton: {
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					const u64 packed = static_cast<u64>(d2);
					const i32 x = static_cast<i16>(packed & 0xFFFFu);
					const i32 y = static_cast<i16>((packed >> 16) & 0xFFFFu);
					const MouseButton button = static_cast<MouseButton>((packed >> 32) & 0xFFu);
					const bool down = ((packed >> 40) & 1u) != 0;
					DispatchMouseButton(*impl, button, down, {x, y}, InputInternal::CurrentMods());
				}
				return true;
			}
			case SyntheticEventSubtype::MouseWheel: {
				if (Window::Impl* impl = ResolveWindowById(static_cast<u64>(d1))) {
					const u64 packed = static_cast<u64>(d2);
					const i32 x = static_cast<i16>(packed & 0xFFFFu);
					const i32 y = static_cast<i16>((packed >> 16) & 0xFFFFu);
					const i32 wx = static_cast<i16>((packed >> 32) & 0xFFFFu);
					const i32 wy = static_cast<i16>((packed >> 48) & 0xFFFFu);
					DispatchMouseWheel(*impl, {static_cast<f32>(wx) / 256.0f, static_cast<f32>(wy) / 256.0f}, {x, y},
									   InputInternal::CurrentMods());
				}
				return true;
			}
			default:
				return false;
			}
		}

		void MaybeWrapCursor(Window::Impl& impl, Vec2I screenPx) {
			if (impl.cursorMode != CursorMode::Wrapped || !impl.focused) {
				return;
			}
			const Window* window = impl.self.Get();
			if (!window) {
				return;
			}
			const RectI bounds = window->GetMonitor().bounds;
			const Vec2I landing = WindowInternal::CursorWrapLanding(screenPx, bounds);
			if (landing == screenPx) {
				return;
			}
			const f32 scale = impl.scale > 0.0f ? impl.scale : 1.0f;
			CGWarpMouseCursorPosition(CGPointMake(static_cast<CGFloat>(landing.x) / scale, static_cast<CGFloat>(landing.y) / scale));
			InputInternal::ShiftMouseOrigin({landing.x - screenPx.x, landing.y - screenPx.y});
			InputInternal::SetMouseScreenPosition(landing);
		}

	} // anonymous namespace

	void EnsureApplicationInitialized() {
		if (_appInitialized) {
			return;
		}
		_appInitialized = true;
		@autoreleasepool {
			// prevent macOS App Nap timer coalescing from throttling frame pacing and worker waits
			if (!_activityToken) {
				_activityToken = [[NSProcessInfo processInfo]
					beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
									  reason:@"Shalltear Engine"];
			}
			if (!_waitTimerQueue) {
				dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
				_waitTimerQueue = dispatch_queue_create("ShalltearWaitTimer", attr);
			}

			// disable macOS press-and-hold accent picker so held keys repeat instead of opening an OS HUD
			[[NSUserDefaults standardUserDefaults] registerDefaults:@{@"ApplePressAndHoldEnabled" : @NO}];

			NSApplication* app = [NSApplication sharedApplication];
			if (!app.activationPolicy || app.activationPolicy == NSApplicationActivationPolicyProhibited) {
				[app setActivationPolicy:NSApplicationActivationPolicyRegular];
			}
			if (!app.delegate) {
				_appDelegate = [[ShalltearAppDelegate alloc] init];
				[app setDelegate:_appDelegate];
			}
			if (!app.mainMenu) {
				NSMenu* mainMenu = [[NSMenu alloc] init];
				NSMenuItem* appItem = [[NSMenuItem alloc] init];
				[mainMenu addItem:appItem];
				NSMenu* appMenu = [[NSMenu alloc] init];
				NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
				[appMenu addItem:quitItem];
				[appItem setSubmenu:appMenu];
				[app setMainMenu:mainMenu];
			}
			[app finishLaunching];
			while (NSEvent* startup = [app nextEventMatchingMask:NSEventMaskAny
													   untilDate:nil
														  inMode:NSDefaultRunLoopMode
														 dequeue:YES]) {
				[app sendEvent:startup];
			}

			_screenObserver = [[NSNotificationCenter defaultCenter]
				addObserverForName:NSApplicationDidChangeScreenParametersNotification
							object:nil
							 queue:nil
						usingBlock:^(NSNotification*) {
						  WindowInternal::GetState().monitorsDirty = true;
						}];

			_deactivateObserver = [[NSNotificationCenter defaultCenter]
				addObserverForName:NSApplicationDidResignActiveNotification
							object:nil
							 queue:nil
						usingBlock:^(NSNotification*) {
						  WindowInternal::SystemState& state = WindowInternal::GetState();
						  if (Window* focused = state.focused.Get()) {
							  if (Window::Impl* impl = WindowInternalAccess::GetImpl(*focused)) {
								  if (impl->visible) {
									  HandleWindowFocusChange(*impl, false);
								  }
							  }
						  }
						}];
		}
	}

	void PrepareApplicationForSession() {
		EnsureApplicationInitialized();
		_sigtermRequested = 0;
		if (!_sigtermInstalled) {
			struct sigaction action{};
			action.sa_handler = &OnSigTerm;
			sigemptyset(&action.sa_mask);
			if (::sigaction(SIGTERM, &action, &_prevSigterm) == 0) {
				_sigtermInstalled = true;
			}
		}
		if (_appDelegate) {
			[_appDelegate shalltearClearSyntheticEvents];
		}
	}

	void TeardownApplicationSession() {
		if (_sigtermInstalled) {
			::sigaction(SIGTERM, &_prevSigterm, nullptr);
			_sigtermInstalled = false;
		}
		_sigtermRequested = 0;
		if (_appDelegate) {
			[_appDelegate shalltearClearSyntheticEvents];
		}
	}

	bool IsDisplayAvailable() {
		return CGMainDisplayID() != kCGNullDirectDisplay;
	}

	SystemCursor EffectiveWindowCursor(const Window::Impl& impl) {
		return impl.edgeCursor != SystemCursor::Count ? impl.edgeCursor : impl.cursor;
	}

	void ApplyWindowCursor(Window::Impl& impl) {
		if (impl.cursorMode == CursorMode::Hidden || impl.cursorMode == CursorMode::Locked) {
			return;
		}
		[CursorForSystem(EffectiveWindowCursor(impl)) set];
	}

	void ApplyCursorMode(Window::Impl& impl, CursorMode mode) {
		impl.cursorMode = mode;
		const bool hide = mode == CursorMode::Hidden || mode == CursorMode::Locked;
		const bool lock = mode == CursorMode::Locked;
		SetCursorHidden(impl, hide);
		SetMouseDisassociated(impl, lock);
		if (!hide && impl.mouseInside) {
			ApplyWindowCursor(impl);
		}
	}

	void ReleaseCursorMode(Window::Impl& impl) {
		SetMouseDisassociated(impl, false);
		SetCursorHidden(impl, false);
	}

	void HandleWindowFocusChange(Window::Impl& impl, bool gained) {
		WindowInternal::SystemState& state = WindowInternal::GetState();
		if (gained) {
			if (Window* previous = state.focused.Get()) {
				if (previous->GetInstanceId() != impl.self.GetInstanceId()) {
					if (Window::Impl* prevImpl = WindowInternalAccess::GetImpl(*previous)) {
						prevImpl->focused = false;
						if (CanPublish(*prevImpl)) {
							WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{prevImpl->self, false});
						}
					}
				}
			}
			const bool changed = !impl.focused || state.focused.GetInstanceId() != impl.self.GetInstanceId();
			impl.focused = true;
			state.focused = impl.self;
			if (changed && CanPublish(impl)) {
				WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{impl.self, true});
			}
			return;
		}

		const bool wasFocused = impl.focused || state.focused.GetInstanceId() == impl.self.GetInstanceId();
		impl.focused = false;
		if (state.focused.GetInstanceId() == impl.self.GetInstanceId()) {
			state.focused = nullptr;
		}
		ReleaseCursorMode(impl);
		impl.commandHeldKeys.clear();
		const Vec2I mousePos = Input::GetMousePosition(impl.self);
		InputInternal::ReleaseHeldInput(impl.self, mousePos);
		if (wasFocused && CanPublish(impl)) {
			WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{impl.self, false});
		}
	}

	void DispatchCodepoint(Window::Impl& impl, char32_t codepoint, KeyMod mods) {
		// fuse UTF-16 surrogate pairs into one Unicode scalar value
		if (codepoint >= 0xD800u && codepoint <= 0xDBFFu) {
			impl.pendingHighSurrogate = static_cast<char16_t>(codepoint);
			return;
		}
		if (codepoint >= 0xDC00u && codepoint <= 0xDFFFu) {
			if (impl.pendingHighSurrogate != 0) {
				const u32 hi = static_cast<u32>(impl.pendingHighSurrogate) - 0xD800u;
				const u32 lo = static_cast<u32>(codepoint) - 0xDC00u;
				codepoint = 0x10000u + ((hi << 10) | lo);
				impl.pendingHighSurrogate = 0;
			} else {
				return;
			}
		} else {
			impl.pendingHighSurrogate = 0;
		}

		// filter ASCII control characters and private-use macOS function key scalars
		if (codepoint < 0x20u || codepoint == 0x7Fu || (codepoint >= 0xF700u && codepoint <= 0xF8FFu)) {
			return;
		}
		const bool ctrlHeld = HasFlag(mods, KeyMod::Ctrl);
		const bool altHeld = HasFlag(mods, KeyMod::Alt);
		if (ctrlHeld && !altHeld) {
			return;
		}
		if (HasFlag(mods, KeyMod::Super)) {
			return;
		}
		InputEvent ev;
		ev.type = InputEventType::Text;
		ev.window = impl.self;
		ev.mods = mods;
		ev.codepoint = codepoint;
		InputInternal::PushEvent(ev);
	}

	void DispatchTextString(Window::Impl& impl, NSString* text, KeyMod mods) {
		if (!text || text.length == 0) {
			return;
		}
		const NSUInteger len = text.length;
		for (NSUInteger i = 0; i < len; ++i) {
			const unichar unit = [text characterAtIndex:i];
			DispatchCodepoint(impl, static_cast<char32_t>(unit), mods);
		}
	}

	void DispatchKey(Window::Impl& impl, Key key, u16 scancode, bool down, bool repeat, KeyMod mods) {
		if (key == Key::Unknown) {
			return;
		}
		InputEvent ev;
		ev.type = down ? InputEventType::KeyDown : InputEventType::KeyUp;
		ev.window = impl.self;
		ev.mods = mods;
		ev.key = key;
		ev.scancode = scancode;
		ev.repeat = down && repeat;
		InputInternal::PushEvent(ev);
	}

	void DispatchMouseMove(Window::Impl& impl, Vec2I clientPx, Vec2 deltaPx, KeyMod mods) {
		if (!impl.mouseInside) {
			impl.mouseInside = true;
			InputEvent enter;
			enter.type = InputEventType::MouseEnter;
			enter.window = impl.self;
			enter.mods = mods;
			enter.mousePosPx = clientPx;
			InputInternal::PushEvent(enter);
		}
		const Vec2I screenPx = ScreenPxFromClientPx(impl, clientPx);
		InputInternal::SetMouseScreenPosition(screenPx);
		if (impl.mouseDisassociated) {
			InputInternal::AddRawMouseDelta(deltaPx);
		}
		InputEvent move;
		move.type = InputEventType::MouseMove;
		move.window = impl.self;
		move.mods = mods;
		move.mousePosPx = clientPx;
		InputInternal::PushEvent(move);
		MaybeWrapCursor(impl, screenPx);
	}

	void DispatchMouseButton(Window::Impl& impl, MouseButton button, bool down, Vec2I clientPx, KeyMod mods) {
		if (button == MouseButton::Count) {
			return;
		}
		const Vec2I screenPx = ScreenPxFromClientPx(impl, clientPx);
		InputInternal::SetMouseScreenPosition(screenPx);
		InputEvent ev;
		ev.type = down ? InputEventType::MouseDown : InputEventType::MouseUp;
		ev.window = impl.self;
		ev.mods = mods;
		ev.mousePosPx = clientPx;
		ev.button = button;
		InputInternal::PushEvent(ev);
	}

	void DispatchMouseWheel(Window::Impl& impl, Vec2 notches, Vec2I clientPx, KeyMod mods) {
		InputEvent ev;
		ev.type = InputEventType::MouseWheel;
		ev.window = impl.self;
		ev.mods = mods;
		ev.mousePosPx = clientPx;
		ev.wheel = notches;
		InputInternal::PushEvent(ev);
	}

	void DispatchCloseRequest(Window::Impl& impl) {
		if (CanPublish(impl)) {
			WindowEvents::CloseRequested.Publish(EventBus::GetGlobal(), WindowCloseRequestedEvent{impl.self});
		}
	}

	void SyncWindowGeometry(Window::Impl& impl, bool liveResize) {
		if (!impl.view || !impl.nsWindow || impl.suppressMoveResize) {
			return;
		}
		const f32 scale = WindowBackingScale(impl.nsWindow);
		impl.scale = scale;
		const NSSize backing = [impl.view convertSizeToBacking:impl.view.bounds.size];
		const Vec2I newSize{std::max(0, static_cast<i32>(std::lround(backing.width))),
							std::max(0, static_cast<i32>(std::lround(backing.height)))};
		if (impl.metalLayer) {
			impl.metalLayer.contentsScale = scale;
			if (newSize.x > 0 && newSize.y > 0) {
				impl.metalLayer.drawableSize = CGSizeMake(newSize.x, newSize.y);
			}
		}
		if (newSize != impl.clientSize) {
			impl.clientSize = newSize;
			if (impl.state == WindowState::Normal) {
				impl.restoredClientSize = newSize;
			}
			if (CanPublish(impl)) {
				WindowEvents::Resized.Publish(EventBus::GetGlobal(), WindowResizedEvent{impl.self, newSize, liveResize});
			}
		}
	}

	void SyncWindowPosition(Window::Impl& impl) {
		if (!impl.nsWindow || impl.suppressMoveResize || impl.state == WindowState::Minimized) {
			return;
		}
		const Vec2I pos = CocoaOriginToTopLeftPx(impl.nsWindow.frame, impl.scale);
		if (pos != impl.position) {
			impl.position = pos;
			if (impl.state == WindowState::Normal) {
				impl.restoredPosition = pos;
			}
			if (CanPublish(impl)) {
				WindowEvents::Moved.Publish(EventBus::GetGlobal(), WindowMovedEvent{impl.self, pos});
			}
		}
	}

	void SyncBackingScale(Window::Impl& impl) {
		if (!impl.nsWindow || !impl.view) {
			return;
		}
		const f32 newScale = WindowBackingScale(impl.nsWindow);
		if (std::fabs(newScale - impl.scale) < 0.001f) {
			return;
		}
		impl.scale = newScale;
		ApplySizeConstraints(impl, impl.state == WindowState::Fullscreen);
		if (impl.metalLayer) {
			impl.metalLayer.contentsScale = newScale;
		}
		const RectI suggested = CocoaRectToTopLeftPx(impl.nsWindow.frame, newScale);
		if (CanPublish(impl)) {
			WindowEvents::DPIChanged.Publish(EventBus::GetGlobal(), WindowDPIChangedEvent{impl.self, newScale, suggested});
		}
		SyncWindowGeometry(impl, false);
	}

} // namespace Shalltear::MacOS

namespace Shalltear::WindowBackend {

	void Pump() {
		@autoreleasepool {
			MacOS::EnsureApplicationInitialized();
			bool dispatchedNative = false;
			for (;;) {
				NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
													untilDate:nil
													   inMode:NSDefaultRunLoopMode
													  dequeue:YES];
				if (!event) {
					break;
				}
				if (MacOS::HandleSyntheticEvent(event)) {
					continue;
				}
				[NSApp sendEvent:event];
				dispatchedNative = true;
			}
			if (MacOS::_appDelegate) {
				NSArray<NSEvent*>* queued = [MacOS::_appDelegate shalltearDrainSyntheticEvents];
				for (NSEvent* event in queued) {
					MacOS::HandleSyntheticEvent(event);
				}
			}
			if (MacOS::_sigtermRequested != 0) {
				MacOS::_sigtermRequested = 0;
				MacOS::DispatchCloseToAllWindows();
			}
			if (dispatchedNative) {
				[NSApp updateWindows];
			}
		}
	}

	void Wait(f64 timeoutSeconds) {
		if (timeoutSeconds <= 0.0) {
			return;
		}
		@autoreleasepool {
			MacOS::EnsureApplicationInitialized();
			if (MacOS::_sigtermRequested != 0 || (MacOS::_appDelegate && [MacOS::_appDelegate shalltearHasSyntheticEvents])) {
				return;
			}
			if (MacOS::_appDelegate) {
				[MacOS::_appDelegate shalltearSetWaiting:YES];
				if (MacOS::_sigtermRequested != 0 || [MacOS::_appDelegate shalltearHasSyntheticEvents]) {
					[MacOS::_appDelegate shalltearSetWaiting:NO];
					return;
				}
			}
			const f64 clampedSeconds = std::min(timeoutSeconds, 1.0e7);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(clampedSeconds);
			const u64 generation = ++MacOS::_waitGeneration;
			dispatch_source_t timer = nil;
			if (MacOS::_waitTimerQueue) {
				timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, MacOS::_waitTimerQueue);
				if (timer) {
					const i64 delayNs = std::max<i64>(1, static_cast<i64>(clampedSeconds * 1.0e9));
					dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, delayNs), DISPATCH_TIME_FOREVER, 0);
					dispatch_source_set_event_handler(timer, ^{
					  NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
														 location:NSZeroPoint
													modifierFlags:0
														timestamp:0
													 windowNumber:0
														  context:nil
														  subtype:static_cast<short>(MacOS::SyntheticEventSubtype::WaitTimeout)
															data1:static_cast<NSInteger>(generation)
															data2:0];
					  if (wake) {
						  [NSApp postEvent:wake atStart:YES];
					  }
					});
					dispatch_resume(timer);
				}
			}
			for (;;) {
				if (MacOS::_sigtermRequested != 0 || (MacOS::_appDelegate && [MacOS::_appDelegate shalltearHasSyntheticEvents])) {
					break;
				}
				const auto now = std::chrono::steady_clock::now();
				if (now >= deadline) {
					break;
				}
				const f64 remaining = std::chrono::duration<f64>(deadline - now).count();
				NSDate* until = [NSDate dateWithTimeIntervalSinceNow:timer ? (remaining + 0.05) : remaining];
				NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
													untilDate:until
													   inMode:NSDefaultRunLoopMode
													  dequeue:NO];
				if (!event) {
					break;
				}
				if (event.type == NSEventTypeApplicationDefined &&
					static_cast<MacOS::SyntheticEventSubtype>(event.subtype) == MacOS::SyntheticEventSubtype::WaitTimeout) {
					[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:nil inMode:NSDefaultRunLoopMode dequeue:YES];
					if (static_cast<u64>(event.data1) == generation) {
						break;
					}
					continue;
				}
				if (event.type == NSEventTypeAppKitDefined && event.subtype == NSEventSubtypeWindowMoved) {
					Window::Impl* target = MacOS::ResolveWindowByNumber(event.windowNumber);
					if (!target || !target->visible) {
						NSEvent* ignored = [NSApp nextEventMatchingMask:NSEventMaskAny
															  untilDate:nil
																 inMode:NSDefaultRunLoopMode
																dequeue:YES];
						if (ignored) {
							[NSApp sendEvent:ignored];
						}
						continue;
					}
				}
				break;
			}
			if (timer) {
				dispatch_source_cancel(timer);
			}
			if (MacOS::_appDelegate) {
				[MacOS::_appDelegate shalltearSetWaiting:NO];
			}
		}
	}

	void Sleep(f64 seconds) {
		Platform::SleepFor(seconds);
	}

} // namespace Shalltear::WindowBackend

@implementation ShalltearAppDelegate

- (instancetype)init {
	self = [super init];
	if (self) {
		_syntheticEvents = [[NSMutableArray alloc] init];
		_waiting = NO;
	}
	return self;
}

- (void)shalltearPostSyntheticEvent:(NSEvent*)event {
	if (!event) {
		return;
	}
	BOOL shouldWake = NO;
	@synchronized(self) {
		[_syntheticEvents addObject:event];
		shouldWake = _waiting;
	}
	if (shouldWake && NSApp) {
		NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
										   location:NSZeroPoint
									  modifierFlags:0
										  timestamp:0
									   windowNumber:0
											context:nil
											subtype:static_cast<short>(Shalltear::MacOS::SyntheticEventSubtype::Wake)
											  data1:0
											  data2:0];
		if (wake) {
			[NSApp postEvent:wake atStart:YES];
		}
	}
}

- (NSArray<NSEvent*>*)shalltearDrainSyntheticEvents {
	@synchronized(self) {
		if (_syntheticEvents.count == 0) {
			return @[];
		}
		NSArray<NSEvent*>* copy = [_syntheticEvents copy];
		[_syntheticEvents removeAllObjects];
		return copy;
	}
}

- (BOOL)shalltearHasSyntheticEvents {
	@synchronized(self) {
		return _syntheticEvents.count > 0;
	}
}

- (void)shalltearClearSyntheticEvents {
	@synchronized(self) {
		[_syntheticEvents removeAllObjects];
	}
}

- (void)shalltearSetWaiting:(BOOL)waiting {
	@synchronized(self) {
		_waiting = waiting;
	}
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
	(void)sender;
	Shalltear::MacOS::DispatchCloseToAllWindows();
	return NSTerminateCancel;
}

@end
