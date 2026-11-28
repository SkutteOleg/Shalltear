#include "Window/WindowInternal.h"

#include "Input/InputInternal.h"
#include "Input/TextInputInternal.h"
#include "Localization/LocalizationInternal.h"
#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidInput.h"
#include "Platform/Android/AndroidServices.h"
#include "Platform/LinuxKernel/LinuxSleep.h"
#include "Platform/Services.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Permissions.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/native_window.h>

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		ANativeWindow* surface = nullptr;
		Vec2I sizePx{};
		Vec2I renderSize{};
		bool focused = false;
		bool vsyncHint = true;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		// TRIM_MEMORY_RUNNING_CRITICAL and TRIM_MEMORY_COMPLETE of ComponentCallbacks2
		constexpr i32 TRIM_RUNNING_CRITICAL = 15;
		constexpr i32 TRIM_COMPLETE = 80;
		constexpr u64 DISPLAY_ID = 1;
		// KeyCharacterMap.COMBINING_ACCENT, set on dead keys
		constexpr u32 COMBINING_ACCENT = 0x80000000u;

		Window::Impl* _window = nullptr;
		bool _stopped = false;
		bool _activityFocused = false;
		// surface for the next window (given early or left by the last)
		ANativeWindow* _pendingSurface = nullptr;
		Vec2I _pendingSizePx{};
		MonitorInfo _display{DISPLAY_ID, "Display", {}, {}, 1.0f, true, 0.0f};
		ANativeWindow* _rateSurface = nullptr;
		i32 _rateTarget = 0;
		Android::FrameRateRequest _rateRequest;

		void RefreshSuspended() {
			WindowInternal::GetState().suspended = _stopped || (_window && !_window->surface);
		}

		void ReadDisplay(i32 densityDPI = 0) {
			const Vec2I sizePx = _window ? _window->sizePx : Vec2I{};
			_display.bounds = RectI{0, 0, sizePx.x, sizePx.y};
			_display.workArea = _display.bounds;
			i32 density = densityDPI;
			if (AAssetManager* assets = static_cast<AAssetManager*>(Android::GetAssetManager())) {
				AConfiguration* configuration = ::AConfiguration_new();
				::AConfiguration_fromAssetManager(configuration, assets);
				if (density <= 0) {
					density = ::AConfiguration_getDensity(configuration);
				}
				const i32 touchscreen = ::AConfiguration_getTouchscreen(configuration);
				::AConfiguration_delete(configuration);
				if (touchscreen != ACONFIGURATION_TOUCHSCREEN_ANY) {
					InputInternal::SetTouchScreen(touchscreen != ACONFIGURATION_TOUCHSCREEN_NOTOUCH);
				}
			}
			if (density > 0 && density != ACONFIGURATION_DENSITY_ANY && density != ACONFIGURATION_DENSITY_NONE) {
				_display.scale = static_cast<f32>(density) / static_cast<f32>(ACONFIGURATION_DENSITY_MEDIUM);
			}
			if (const auto refreshRate = Android::GetBridge().GetHooks().refreshRate) {
				_display.refreshRate = refreshRate();
			}
		}

		void RequestFrameRate() {
			if (!_window || !_window->surface) {
				return;
			}
			const i32 target = std::max(Time::GetTargetFrameRate(), 0);
			if (_rateSurface == _window->surface && _rateTarget == target) {
				return;
			}
			_rateSurface = _window->surface;
			_rateTarget = target;
			const f32 rate = static_cast<f32>(target);
			const i32 result = ::ANativeWindow_setFrameRate(_window->surface, rate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
			_rateRequest = Android::FrameRateRequest{rate, result, _rateRequest.count + 1};
			if (result != 0) {
				SLT_LOG_WARN("Application", "the display couldn't set frame rate {} (error {})", target, result);
			} else if (target > 0) {
				SLT_LOG_INFO("Application", "frame rate {} asked of the display", target);
			} else {
				SLT_LOG_INFO("Application", "the display's default frame rate asked");
			}
		}

		void ReadConfiguration(EventBus& bus, i32 densityDPI) {
			const f32 scale = _display.scale;
			ReadDisplay(densityDPI);
			if (_window && _display.scale != scale) {
				WindowEvents::DPIChanged.Publish(bus, WindowDPIChangedEvent{_window->self, _display.scale, _display.bounds});
			}
		}

		void PublishSurface(bool available) {
			EventBus& bus = EventBus::GetGlobal();
			WindowEvents::SurfaceChanged.Publish(bus, WindowSurfaceEvent{_window->self, available});
			WindowEvents::StateChanged.Publish(bus, WindowStateEvent{_window->self, available ? WindowState::Fullscreen : WindowState::Minimized});
		}

		void ReleaseSurface() {
			if (_pendingSurface) {
				::ANativeWindow_release(_pendingSurface);
				_pendingSurface = nullptr;
			}
			if (!_window || !_window->surface) {
				return;
			}
			// handlers should drop their swapchain before native window release
			PublishSurface(false);
			::ANativeWindow_release(_window->surface);
			_window->surface = nullptr;
			_rateSurface = nullptr;
			RefreshSuspended();
		}

		void TakeSurface(void* pointer, Vec2I sizePx) {
			ANativeWindow* surface = static_cast<ANativeWindow*>(pointer);
			if (!_window) {
				if (_pendingSurface) {
					::ANativeWindow_release(_pendingSurface);
				}
				_pendingSurface = surface;
				_pendingSizePx = sizePx;
				return;
			}
			if (_window->surface == surface) {
				if (surface) {
					::ANativeWindow_release(surface);
				}
			} else {
				ReleaseSurface();
			}
			if (!surface) {
				return;
			}
			const bool given = !_window->surface;
			const bool resized = _window->sizePx != sizePx;
			_window->surface = surface;
			_window->sizePx = sizePx;
			ReadDisplay();
			RefreshSuspended();
			if (given) {
				RequestFrameRate();
				PublishSurface(true);
			}
			if (resized) {
				WindowEvents::Resized.Publish(EventBus::GetGlobal(), WindowResizedEvent{_window->self, sizePx, false});
			}
		}

		void SetFocus(bool focused) {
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
			WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{_window->self, focused});
		}

		Vec2I PixelOf(f32 x, f32 y) {
			return Vec2I{static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(y))};
		}

		bool TouchMoved(const InputEvent& event) {
			const InputInternal::State& state = InputInternal::GetState();
			for (u32 i = 0; i < state.touchCount; ++i) {
				const Touch& touch = state.touches[i];
				if (touch.id == event.touchId && touch.phase != TouchPhase::Ended && touch.phase != TouchPhase::Canceled) {
					return touch.positionPx != event.mousePosPx || touch.pressure != event.pressure;
				}
			}
			return false;
		}

		void PostTouch(const Android::InputRecord& input) {
			if (!_window) {
				return;
			}
			InputEvent event;
			switch (static_cast<Android::TouchAction>(input.action)) {
			case Android::TouchAction::Down:
				event.type = InputEventType::TouchDown;
				break;
			case Android::TouchAction::Move:
				event.type = InputEventType::TouchMove;
				break;
			case Android::TouchAction::Up:
				event.type = InputEventType::TouchUp;
				break;
			case Android::TouchAction::Cancel:
				event.type = InputEventType::TouchCancel;
				break;
			default:
				return;
			}
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = PixelOf(input.axes[0], input.axes[1]);
			event.touchId = static_cast<u32>(input.code);
			event.pressure = input.axes[2];
			// unmoved fingers included in Android move events
			if (event.type != InputEventType::TouchMove || TouchMoved(event)) {
				InputInternal::PushEvent(event);
			}
		}

		void PostKey(const Android::InputRecord& input) {
			if (!_window) {
				return;
			}
			InputEvent event;
			event.type = input.down ? InputEventType::KeyDown : InputEventType::KeyUp;
			event.window = _window->self;
			event.mods = Android::ModsFromMetaState(input.metaState);
			event.mousePosPx = InputInternal::GetState().mouseScreenPos;
			event.key = Android::KeyFromKeyCode(input.code);
			event.scancode = static_cast<u16>(input.scanCode);
			event.repeat = input.down && input.repeat > 0;
			InputInternal::PushEvent(event);

			const bool typed = input.down && (static_cast<u32>(input.character) & COMBINING_ACCENT) == 0 && input.character >= 0x20 &&
							   input.character != 0x7F;
			if (!typed || (HasFlag(event.mods, KeyMod::Ctrl) && !HasFlag(event.mods, KeyMod::Alt))) {
				return;
			}
			InputEvent text;
			text.type = InputEventType::Text;
			text.window = _window->self;
			text.mods = event.mods;
			text.codepoint = static_cast<char32_t>(input.character);
			InputInternal::PushEvent(text);
		}

		void PostBack() {
			if (!_window) {
				return;
			}
			for (const InputEventType type : {InputEventType::KeyDown, InputEventType::KeyUp}) {
				InputEvent event;
				event.type = type;
				event.window = _window->self;
				event.mods = InputInternal::CurrentMods();
				event.mousePosPx = InputInternal::GetState().mouseScreenPos;
				event.key = Key::Escape;
				InputInternal::PushEvent(event);
			}
		}

		bool ButtonOf(i32 bit, MouseButton& outButton) {
			switch (bit) {
			case Android::BUTTON_PRIMARY:
				outButton = MouseButton::Left;
				return true;
			case Android::BUTTON_SECONDARY:
				outButton = MouseButton::Right;
				return true;
			case Android::BUTTON_TERTIARY:
				outButton = MouseButton::Middle;
				return true;
			case Android::BUTTON_BACK:
				outButton = MouseButton::X1;
				return true;
			case Android::BUTTON_FORWARD:
				outButton = MouseButton::X2;
				return true;
			default:
				return false;
			}
		}

		void PostMouse(const Android::InputRecord& input) {
			if (!_window) {
				return;
			}
			const bool locked = _window->cursorMode == CursorMode::Locked;
			if (static_cast<Android::MouseAction>(input.action) == Android::MouseAction::Relative) {
				if (locked) {
					InputInternal::AddRawMouseDelta(Vec2(input.axes[0], input.axes[1]));
				}
				return;
			}
			InputEvent event;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = locked ? _window->self->ScreenToClient(InputInternal::GetState().mouseScreenPos) : PixelOf(input.axes[0], input.axes[1]);
			switch (static_cast<Android::MouseAction>(input.action)) {
			case Android::MouseAction::Move:
				if (locked) {
					return;
				}
				event.type = InputEventType::MouseMove;
				break;
			case Android::MouseAction::Press:
			case Android::MouseAction::Release:
				if (!ButtonOf(input.code, event.button)) {
					return;
				}
				event.type = static_cast<Android::MouseAction>(input.action) == Android::MouseAction::Press ? InputEventType::MouseDown
																											: InputEventType::MouseUp;
				break;
			case Android::MouseAction::Scroll:
				event.type = InputEventType::MouseWheel;
				event.wheel = Vec2(input.axes[2], input.axes[3]);
				break;
			default:
				return;
			}
			InputInternal::SetMouseScreenPosition(_window->self->ClientToScreen(event.mousePosPx));
			InputInternal::PushEvent(event);
		}

		void HandleRecord(const Android::Record& record) {
			EventBus& bus = EventBus::GetGlobal();
			switch (record.kind) {
			case Android::RecordKind::Start:
				SLT_LOG_INFO("Application", "activity started");
				_stopped = false;
				RefreshSuspended();
				break;
			case Android::RecordKind::Resume:
				SLT_LOG_INFO("Application", "activity resumed");
				Android::SetSensorsPaused(false);
				ApplicationEvents::Resumed.Publish(bus, ApplicationResumedEvent{});
				break;
			case Android::RecordKind::Pause:
				SLT_LOG_INFO("Application", "activity paused");
				Android::SetSensorsPaused(true);
				ApplicationEvents::Suspending.Publish(bus, ApplicationSuspendingEvent{});
				break;
			case Android::RecordKind::Stop:
				SLT_LOG_INFO("Application", "activity stopped");
				_stopped = true;
				RefreshSuspended();
				break;
			case Android::RecordKind::Destroy:
				SLT_LOG_INFO("Application", "activity destroyed{}", record.value ? " (finishing)" : "");
				if (record.value && _window) {
					WindowEvents::CloseRequested.Publish(bus, WindowCloseRequestedEvent{_window->self});
				}
				break;
			case Android::RecordKind::Focus:
				SLT_LOG_INFO("Application", "focus {}", record.value ? "gained" : "lost");
				_activityFocused = record.value != 0;
				SetFocus(_activityFocused);
				break;
			case Android::RecordKind::TrimMemory:
				SLT_LOG_INFO("Application", "memory trim level {}", record.value);
				if (record.value == TRIM_RUNNING_CRITICAL || record.value >= TRIM_COMPLETE) {
					ApplicationEvents::MemoryLow.Publish(bus, ApplicationMemoryLowEvent{});
				}
				break;
			case Android::RecordKind::Configuration:
				SLT_LOG_INFO("Application", "configuration changed");
				ReadConfiguration(bus, record.value);
				LocalizationInternal::RefreshSystemLanguage();
				break;
			case Android::RecordKind::Back:
				SLT_LOG_INFO("Application", "back");
				PostBack();
				break;
			case Android::RecordKind::Touch:
				PostTouch(record.input);
				break;
			case Android::RecordKind::Key:
				PostKey(record.input);
				break;
			case Android::RecordKind::Mouse:
				PostMouse(record.input);
				break;
			case Android::RecordKind::GamepadAdded:
				Android::ConnectGamepad(record.input.device);
				break;
			case Android::RecordKind::GamepadRemoved:
				Android::DisconnectGamepad(record.input.device);
				break;
			case Android::RecordKind::GamepadKey:
				Android::SetGamepadKey(record.input.device, record.input.code, record.input.down);
				break;
			case Android::RecordKind::GamepadAxes:
				Android::SetGamepadAxes(record.input.device, record.input.axes);
				break;
			case Android::RecordKind::TextState:
				if (auto* text = static_cast<Android::TextStateRecord*>(record.pointer)) {
					TextInputInternal::Deliver(text->state, text->stamp);
					Delete(text);
				}
				break;
			case Android::RecordKind::TextSubmit:
				TextInputInternal::Submit();
				break;
			case Android::RecordKind::Insets:
				Platform::Services::PostInsets({static_cast<i32>(record.input.axes[0]), static_cast<i32>(record.input.axes[1]),
												static_cast<i32>(record.input.axes[2]), static_cast<i32>(record.input.axes[3])});
				break;
			case Android::RecordKind::PermissionAnswered:
				if (auto* answer = static_cast<Android::PermissionRecord*>(record.pointer)) {
					SLT_LOG_INFO("Application", "permission {} {}", answer->name, answer->granted ? "granted" : "denied");
					PermissionEvents::Answered.Publish(
						bus, PermissionAnsweredEvent{answer->name, answer->granted ? PermissionStatus::Granted : PermissionStatus::Denied});
					Delete(answer);
				}
				break;
			case Android::RecordKind::SurfaceCreated:
			case Android::RecordKind::SurfaceChanged: {
				ANativeWindow* surface = static_cast<ANativeWindow*>(record.pointer);
				const Vec2I sizePx = record.kind == Android::RecordKind::SurfaceChanged || !surface
										 ? Vec2I{record.width, record.height}
										 : Vec2I{::ANativeWindow_getWidth(surface), ::ANativeWindow_getHeight(surface)};
				SLT_LOG_INFO("Application", "surface {}x{}", sizePx.x, sizePx.y);
				TakeSurface(record.pointer, sizePx);
				break;
			}
			case Android::RecordKind::SurfaceDestroyed:
				SLT_LOG_INFO("Application", "surface destroyed");
				ReleaseSurface();
				break;
			case Android::RecordKind::ActivityReplaced:
				if (const auto release = Android::GetBridge().GetHooks().releaseReference) {
					release(record.pointer);
				}
				break;
			case Android::RecordKind::None:
				break;
			}
		}

	} // anonymous namespace

} // namespace Shalltear

namespace Shalltear::WindowBackend {

	void Initialize() {
	}

	void Terminate() {
		Android::ForgetGamepads();
	}

	bool CreateNative(Window& window, const WindowDesc& desc) {
		if (_window) {
			return false;
		}
		auto* impl = New<Window::Impl>(MemTag::Platform);
		impl->self = Handle<Window>(&window);
		impl->title = desc.title;
		WindowInternalAccess::GetImpl(window) = impl;
		_window = impl;
		if (_pendingSurface) {
			impl->surface = _pendingSurface;
			impl->sizePx = _pendingSizePx;
			_pendingSurface = nullptr;
		}
		ReadDisplay();
		RefreshSuspended();
		return true;
	}

	void DestroyNative(Window& window) {
		Window::Impl* impl = WindowInternalAccess::GetImpl(window);
		if (!impl) {
			return;
		}
		if (impl->surface) {
			if (_pendingSurface) {
				::ANativeWindow_release(_pendingSurface);
			}
			_pendingSurface = impl->surface;
			_pendingSizePx = impl->sizePx;
		}
		if (_window == impl) {
			_window = nullptr;
			RefreshSuspended();
		}
		WindowInternalAccess::GetImpl(window) = nullptr;
		Delete(impl);
	}

	void Pump() {
		static std::vector<Android::Record> records;
		records.clear();
		Android::EventQueue& queue = Android::GetBridge().GetQueue();
		queue.Drain(records);
		for (const Android::Record& record : records) {
			HandleRecord(record);
			if (record.awaited) {
				queue.Acknowledge(record.sequence);
			}
		}
		// focus may arrive before window creation
		if (_window && _window->focused != _activityFocused) {
			SetFocus(_activityFocused);
		}
		RequestFrameRate();
		Android::PollSensors();
	}

	void Wait(f64 timeoutSeconds) {
		Android::GetBridge().GetQueue().Wait(timeoutSeconds);
	}

	void Sleep(f64 seconds) {
		if (seconds > 0.0) {
			Platform::SleepFor(seconds);
		}
	}

	void EnumerateMonitors(Vector<MonitorInfo>& outMonitors) {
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
		return {};
	}

	bool SetClipboardText(std::string_view text) {
		const auto set = Android::GetBridge().GetHooks().setClipboardText;
		return set && set(text);
	}

	str GetClipboardText() {
		const auto get = Android::GetBridge().GetHooks().clipboardText;
		return get ? get() : str();
	}

} // namespace Shalltear::WindowBackend

namespace Shalltear::Android {

	FrameRateRequest GetFrameRateRequest() {
		return _rateRequest;
	}

} // namespace Shalltear::Android

namespace Shalltear {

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
		return {};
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
		return _impl && _impl->surface;
	}

	bool Window::IsFocused() const {
		return _impl && _impl->focused;
	}

	bool Window::IsMinimized() const {
		return _impl && !_impl->surface;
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
		if (!_impl || _impl->cursorMode == mode) {
			return;
		}
		const bool locked = mode == CursorMode::Locked;
		const bool wasLocked = _impl->cursorMode == CursorMode::Locked;
		_impl->cursorMode = mode;
		if (locked == wasLocked) {
			return;
		}
		InputInternal::SetRawDeltaActive(locked);
		if (const auto capture = Android::GetBridge().GetHooks().capturePointer) {
			capture(locked);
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
		handle.system = NativeWindowSystem::Android;
		handle.window = _impl ? _impl->surface : nullptr;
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
