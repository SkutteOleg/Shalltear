#include "Window/WindowInternal.h"

#include "Input/InputInternal.h"
#include "Platform/Posix/PosixSleep.h"
#include "Platform/Services.h"
#include "Platform/iOS/iOSBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#import <CoreFoundation/CoreFoundation.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		void* layer = nullptr;
		Vec2I sizePx{};
		Vec2I renderSize{};
		bool focused = true;
		bool vsyncHint = true;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		constexpr u64 DISPLAY_ID = 1;
		constexpr u32 MAX_PUMP_ITERATIONS = 128;

		Window::Impl* _window = nullptr;
		bool _active = true;
		bool _pendingActive = true;
		bool _backgrounded = false;
		MonitorInfo _display{DISPLAY_ID, "Display", {}, {}, 1.0f, true, 60.0f};

		void RefreshDisplayInfo() {
			const Vec2I sizePx = _window ? _window->sizePx : iOS::GetDrawableSizePx();
			_display.bounds = RectI{0, 0, sizePx.x, sizePx.y};
			_display.workArea = _display.bounds;
			_display.scale = iOS::GetContentScale();
			_display.refreshRate = iOS::GetDisplayRefreshRate();
		}

		void RefreshSuspended() {
			WindowInternal::GetState().suspended = _backgrounded || (_window && !_window->layer);
		}

		void ApplyFocus(bool focused) {
			if (!_window || _window->focused == focused) {
				return;
			}
			_window->focused = focused;
			WindowInternal::SystemState& state = WindowInternal::GetState();
			if (focused) {
				state.focused = _window->self;
			} else {
				if (state.focused == _window->self) {
					state.focused = nullptr;
				}
				InputInternal::ReleaseHeldInput(_window->self, InputInternal::GetState().mouseScreenPos);
			}
			InputInternal::SetApplicationFocused(focused);
			WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{_window->self, focused});
		}

	} // anonymous namespace

	namespace iOS {

		void OnAppActiveChanged(bool active) {
			_pendingActive = active;
		}

		void OnAppBackgroundChanged(bool backgrounded) {
			if (_backgrounded == backgrounded) {
				return;
			}
			_backgrounded = backgrounded;
			RefreshSuspended();
			EventBus& bus = EventBus::GetGlobal();
			if (backgrounded) {
				ApplyFocus(false);
				ApplicationEvents::Suspending.Publish(bus, ApplicationSuspendingEvent{});
			} else {
				ApplicationEvents::Resumed.Publish(bus, ApplicationResumedEvent{});
				ApplyFocus(_active);
			}
		}

		void OnAppMemoryLow() {
			ApplicationEvents::MemoryLow.Publish(EventBus::GetGlobal(), ApplicationMemoryLowEvent{});
		}

		void OnAppWillTerminate() {
			if (_window) {
				WindowEvents::CloseRequested.Publish(EventBus::GetGlobal(), WindowCloseRequestedEvent{_window->self});
			}
		}

		void OnSafeAreaChanged() {
			@autoreleasepool {
				UIWindow* uiWindow = (__bridge UIWindow*)GetUIWindow();
				UIEdgeInsets safe = uiWindow ? uiWindow.safeAreaInsets : UIEdgeInsetsZero;
				const f32 scale = GetContentScale();
				Platform::Services::Insets insets;
				insets.left = std::max<i32>(0, static_cast<i32>(std::lround(safe.left * scale)));
				insets.top = std::max<i32>(0, static_cast<i32>(std::lround(safe.top * scale)));
				insets.right = std::max<i32>(0, static_cast<i32>(std::lround(safe.right * scale)));
				insets.bottom = std::max<i32>(0, static_cast<i32>(std::lround(safe.bottom * scale)));
				Platform::Services::PostInsets(insets);
			}
		}

		void OnViewResized() {
			if (!_window) {
				return;
			}
			const Vec2I newSize = GetDrawableSizePx();
			const f32 oldScale = _display.scale;
			if (newSize == _window->sizePx && std::fabs(GetContentScale() - oldScale) < 0.001f) {
				return;
			}
			_window->sizePx = newSize;
			RefreshDisplayInfo();
			EventBus& bus = EventBus::GetGlobal();
			if (std::fabs(_display.scale - oldScale) >= 0.001f) {
				WindowEvents::DPIChanged.Publish(bus, WindowDPIChangedEvent{_window->self, _display.scale, _display.bounds});
			}
			WindowEvents::Resized.Publish(bus, WindowResizedEvent{_window->self, newSize, false});
		}

		void OnTouchEvent(u32 touchId, TouchPhase phase, Vec2I clientPx, f32 pressure) {
			if (!_window) {
				return;
			}
			InputEvent event;
			switch (phase) {
			case TouchPhase::Began:
				event.type = InputEventType::TouchDown;
				break;
			case TouchPhase::Ended:
				event.type = InputEventType::TouchUp;
				break;
			case TouchPhase::Canceled:
				event.type = InputEventType::TouchCancel;
				break;
			case TouchPhase::Moved:
			default:
				event.type = InputEventType::TouchMove;
				break;
			}
			event.window = _window->self;
			event.mousePosPx = clientPx;
			event.touchId = touchId;
			event.pressure = pressure;
			InputInternal::PushEvent(event);
		}

		void OnKeyEvent(Key key, bool down, bool repeat, KeyMod mods) {
			if (!_window) {
				return;
			}
			InputEvent event;
			event.type = down ? InputEventType::KeyDown : InputEventType::KeyUp;
			event.window = _window->self;
			event.key = key;
			event.mods = mods;
			event.repeat = repeat;
			InputInternal::PushEvent(event);
		}

		void OnTextCodepoint(char32_t codepoint) {
			if (!_window) {
				return;
			}
			InputEvent event;
			event.type = InputEventType::Text;
			event.window = _window->self;
			event.codepoint = codepoint;
			InputInternal::PushEvent(event);
		}

	} // namespace iOS

	namespace WindowBackend {

		void Initialize() {
			InputInternal::SetTouchScreen(true);
			RefreshDisplayInfo();
			iOS::OnSafeAreaChanged();
		}

		void Terminate() {
			_window = nullptr;
			_backgrounded = false;
			_active = true;
			_pendingActive = true;
		}

		bool CreateNative(Window& window, const WindowDesc& desc) {
			if (_window) {
				return false;
			}
			auto* impl = New<Window::Impl>(MemTag::Platform);
			impl->self = Handle<Window>(&window);
			impl->title = desc.title;
			impl->layer = iOS::GetMetalLayer();
			impl->sizePx = iOS::GetDrawableSizePx();
			impl->focused = _active && !_backgrounded;
			WindowInternalAccess::GetImpl(window) = impl;
			_window = impl;

			RefreshDisplayInfo();
			RefreshSuspended();
			iOS::OnSafeAreaChanged();

			WindowInternal::SystemState& state = WindowInternal::GetState();
			if (impl->focused) {
				state.focused = impl->self;
				InputInternal::SetApplicationFocused(true);
			}
			return true;
		}

		void DestroyNative(Window& window) {
			Window::Impl* impl = WindowInternalAccess::GetImpl(window);
			if (!impl) {
				return;
			}
			if (_window == impl) {
				_window = nullptr;
			}
			WindowInternalAccess::GetImpl(window) = nullptr;
			Delete(impl);
			RefreshSuspended();
		}

		void Pump() {
			@autoreleasepool {
				for (u32 i = 0; i < MAX_PUMP_ITERATIONS; ++i) {
					const CFRunLoopRunResult result = CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, true);
					if (result != kCFRunLoopRunHandledSource) {
						break;
					}
				}
			}
			if (_active != _pendingActive) {
				_active = _pendingActive;
				ApplyFocus(_active && !_backgrounded);
			}
		}

		void Wait(f64 timeoutSeconds) {
			@autoreleasepool {
				const CFTimeInterval interval = timeoutSeconds > 0.0 ? timeoutSeconds : 0.0;
				CFRunLoopRunInMode(kCFRunLoopDefaultMode, interval, true);
			}
		}

		void Sleep(f64 seconds) {
			if (seconds > 0.0) {
				Platform::SleepFor(seconds);
			}
		}

		void EnumerateMonitors(Vector<MonitorInfo>& outMonitors) {
			RefreshDisplayInfo();
			outMonitors.clear();
			outMonitors.push_back(_display);
		}

		void EnumerateDisplayModes(u64, Vector<WindowInternal::DisplayMode>&) {
		}

		bool SetDisplayMode(u64, Vec2I, f32, bool) {
			return false;
		}

		void RestoreDisplayMode(u64) {
		}

		Handle<Window> WindowAtPoint(Vec2I, Handle<Window>) {
			return _window ? _window->self : Handle<Window>{};
		}

		bool SetClipboardText(std::string_view utf8) {
			@autoreleasepool {
				NSString* text = [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
				if (!text) {
					return false;
				}
				[UIPasteboard generalPasteboard].string = text;
				return true;
			}
		}

		str GetClipboardText() {
			@autoreleasepool {
				NSString* text = [UIPasteboard generalPasteboard].string;
				return text && text.UTF8String ? str(text.UTF8String) : str();
			}
		}

	} // namespace WindowBackend

	Vec2I Window::GetClientSize() const {
		return _impl ? _impl->sizePx : Vec2I{};
	}

	void Window::SetClientSize(Vec2I) {
	}

	Vec2I Window::GetPosition() const {
		return {};
	}

	void Window::SetPosition(Vec2I) {
	}

	RectI Window::GetRect() const {
		return _impl ? RectI{0, 0, _impl->sizePx.x, _impl->sizePx.y} : RectI{};
	}

	f32 Window::GetContentScale() const {
		return _display.scale;
	}

	Vec2I Window::ClientToScreen(Vec2I clientPx) const {
		return clientPx;
	}

	Vec2I Window::ScreenToClient(Vec2I screenPx) const {
		return screenPx;
	}

	const MonitorInfo& Window::GetMonitor() const {
		return _display;
	}

	WindowPlacement Window::GetPlacement() const {
		return _impl ? WindowPlacement{{0, 0}, _impl->sizePx, WindowState::Fullscreen} : WindowPlacement{};
	}

	void Window::SetPlacement(const WindowPlacement&) {
	}

	void Window::Show() {
	}

	void Window::Hide() {
	}

	void Window::Minimize() {
	}

	void Window::Maximize() {
	}

	void Window::Restore() {
	}

	void Window::Focus() {
	}

	bool Window::IsVisible() const {
		return _impl && _impl->layer != nullptr;
	}

	bool Window::IsFocused() const {
		return _impl && _impl->focused;
	}

	bool Window::IsMinimized() const {
		return _impl && (_backgrounded || !_impl->layer);
	}

	bool Window::IsMaximized() const {
		return false;
	}

	void Window::SetTitle(std::string_view title) {
		if (_impl) {
			_impl->title = str(title);
		}
	}

	void Window::SetIcon(std::span<const WindowIconImage>) {
	}

	str Window::GetTitle() const {
		return _impl ? _impl->title : str();
	}

	WindowFlags Window::GetFlags() const {
		return WindowFlags::None;
	}

	void Window::SetCursor(SystemCursor cursor) {
		if (_impl) {
			_impl->cursor = cursor;
		}
	}

	SystemCursor Window::GetCursor() const {
		return _impl ? _impl->cursor : SystemCursor::Arrow;
	}

	void Window::SetCursorMode(CursorMode mode) {
		if (_impl) {
			_impl->cursorMode = mode;
		}
	}

	CursorMode Window::GetCursorMode() const {
		return _impl ? _impl->cursorMode : CursorMode::Normal;
	}

	void Window::SetHitTestCallback(HitTestFn, void*) {
	}

	void WindowInternal::SetRenderSize(Window& window, Vec2I sizePx) {
		if (Window::Impl* impl = WindowInternalAccess::GetImpl(window)) {
			impl->renderSize = sizePx.x > 0 && sizePx.y > 0 ? sizePx : Vec2I{};
		}
	}

	Vec2I WindowInternal::GetRenderSizeOverride(const Window& window) {
		const Window::Impl* impl = WindowInternalAccess::GetImpl(window);
		return impl ? impl->renderSize : Vec2I{};
	}

	NativeWindowHandle Window::GetNativeHandle() const {
		NativeWindowHandle handle;
		handle.system = NativeWindowSystem::UIKit;
		handle.window = _impl ? _impl->layer : nullptr;
		handle.display = iOS::GetUIWindow();
		return handle;
	}

	void Window::SetVSyncHint(bool hint) {
		if (_impl) {
			_impl->vsyncHint = hint;
		}
	}

	bool Window::GetVSyncHint() const {
		return _impl && _impl->vsyncHint;
	}

} // namespace Shalltear
