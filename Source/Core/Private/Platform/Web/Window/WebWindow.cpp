#include "Window/WindowInternal.h"

#include "Input/InputInternal.h"
#include "Input/TextInputInternal.h"
#include "Platform/Posix/PosixSleep.h"
#include "Platform/Web/WebBridge.h"
#include "Platform/Web/Window/WebKeyMap.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include "Platform/Services.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <emscripten/html5.h>
#include <emscripten/threading.h>

extern "C" {
void ShalltearHostRequest(Shalltear::i32 kind);
Shalltear::i32 ShalltearHostRequestText(Shalltear::i32 kind, const char* text);
void ShalltearHostSetCursor(Shalltear::i32 index);
void ShalltearHostSetTitle(const char* title);
char* ShalltearHostPastedText();
void ShalltearHostReadClipboard(Shalltear::i32* status);
}

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		Vec2I sizePx{};
		Vec2I renderSize{};
		bool focused = false;
		bool vsyncHint = true;
		bool fullscreenWanted = false;
		i32 shownCursor = -2;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		constexpr u64 DISPLAY_ID = 1;
		constexpr size_t DRAIN_BATCH = 64;
		constexpr f64 CLIPBOARD_WAIT_MS = 5000.0;
		constexpr i32 HIDDEN_CURSOR = -1;
		// WheelEvent.deltaMode values
		constexpr i32 WHEEL_PIXEL_MODE = 0;
		constexpr i32 WHEEL_LINE_MODE = 1;
		// 1 notch in Chrome on Windows, desktop's 3 lines
		constexpr f32 WHEEL_PIXELS_PER_NOTCH = 100.0f;
		constexpr f32 WHEEL_LINES_PER_NOTCH = 3.0f;
		// must match ShalltearPage.js + Web.cmake's hand-over
		constexpr const char* CANVAS_SELECTOR = "#canvas";
		MonitorInfo _display{DISPLAY_ID, "Display", {}, {}, 1.0f, true, 0.0f};
		Window::Impl* _window = nullptr;
		Vec2I _pageSizePx{};
		bool _hidden = false;
		bool _pageFocused = false;
		bool _fullscreen = false;
		bool _lockLost = false;
		bool _mouseInside = false;
		u32 _refusalsLogged = 0;
		constinit std::atomic<i32> _clipboardAnswer{0};

		static_assert(static_cast<size_t>(SystemCursor::Count) == 10, "update ShalltearPage.js's CURSORS");
		static_assert(static_cast<u8>(MouseButton::Left) == 0 && static_cast<u8>(MouseButton::Right) == 1 &&
						  static_cast<u8>(MouseButton::Middle) == 2 && static_cast<u8>(MouseButton::X1) == 3 &&
						  static_cast<u8>(MouseButton::X2) == 4,
					  "MouseButton order must match DOM PointerEvent.buttons bit positions");

		bool IsLockMode(CursorMode mode) {
			return mode == CursorMode::Locked || mode == CursorMode::Wrapped;
		}

		WindowState CurrentState() {
			if (_hidden) {
				return WindowState::Minimized;
			}
			return _fullscreen ? WindowState::Fullscreen : WindowState::Normal;
		}

		void PublishState(WindowState before) {
			const WindowState now = CurrentState();
			if (_window && now != before) {
				WindowEvents::StateChanged.Publish(EventBus::GetGlobal(), WindowStateEvent{_window->self, now});
			}
		}

		void ShowCursor(Window::Impl& impl) {
			const i32 shown = impl.cursorMode == CursorMode::Hidden ? HIDDEN_CURSOR : static_cast<i32>(impl.cursor);
			if (shown != impl.shownCursor) {
				impl.shownCursor = shown;
				ShalltearHostSetCursor(shown);
			}
		}

		constexpr u32 CLIPBOARD_FAILED = 0xFFFFFFFFu;

		char* TakeClipboardAnswer() {
			const u32 answer = static_cast<u32>(_clipboardAnswer.exchange(0));
			return answer == 0 || answer == CLIPBOARD_FAILED ? nullptr : reinterpret_cast<char*>(static_cast<uintptr_t>(answer));
		}

		bool IsSize(Vec2I sizePx) {
			return sizePx.x > 0 && sizePx.y > 0;
		}

		void SetBounds(Vec2I sizePx) {
			const RectI bounds{0, 0, sizePx.x, sizePx.y};
			if (_display.bounds != bounds) {
				_display.bounds = bounds;
				_display.workArea = bounds;
				WindowInternal::GetState().monitorsDirty = true;
			}
		}

		void ApplyScale(f32 scale) {
			if (scale <= 0.0f || scale == _display.scale) {
				return;
			}
			_display.scale = scale;
			WindowInternal::GetState().monitorsDirty = true;
			if (_window) {
				const RectI rect{0, 0, _window->sizePx.x, _window->sizePx.y};
				WindowEvents::DPIChanged.Publish(EventBus::GetGlobal(), WindowDPIChangedEvent{_window->self, scale, rect});
			}
		}

		void ApplySize(Vec2I sizePx) {
			if (!_window || _window->sizePx == sizePx) {
				return;
			}
			_window->sizePx = sizePx;
			emscripten_set_canvas_element_size(CANVAS_SELECTOR, sizePx.x, sizePx.y);
			SetBounds(sizePx);
			WindowEvents::Resized.Publish(EventBus::GetGlobal(), WindowResizedEvent{_window->self, sizePx, false});
		}

		void HandleSize(const Web::Record& record) {
			const Vec2I sizePx{record.values[0], record.values[1]};
			if (IsSize(sizePx)) {
				_pageSizePx = sizePx;
			}
			ApplyScale(record.axes[0]);
			if (IsSize(sizePx)) {
				ApplySize(sizePx);
			}
		}

		void HandleRefresh(const Web::Record& record) {
			const f32 rate = static_cast<f32>(record.values[0]);
			if (rate <= 0.0f || rate == _display.refreshRate) {
				return;
			}
			_display.refreshRate = rate;
			WindowInternal::GetState().monitorsDirty = true;
			SLT_LOG_INFO("Platform", "display refresh rate {} Hz (measured by the page)", record.values[0]);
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

		void HandleVisibility(const Web::Record& record) {
			const bool visible = record.values[0] != 0;
			const bool transition = record.values[1] == static_cast<i32>(Web::VisibilityCause::PageTransition);
			if (visible == !_hidden) {
				return;
			}
			const WindowState before = CurrentState();
			_hidden = !visible;
			WindowInternal::GetState().suspended = _hidden;
			EventBus& bus = EventBus::GetGlobal();
			if (visible) {
				SLT_LOG_INFO("Application", "{}", transition ? "page shown from the back/forward cache" : "page shown");
				ApplicationEvents::Resumed.Publish(bus, ApplicationResumedEvent{});
			} else {
				if (_window) {
					InputInternal::ReleaseHeldInput(_window->self, InputInternal::GetState().mouseScreenPos);
				}
				SLT_LOG_INFO("Application", "{}", transition ? "page hidden by a navigation" : "page hidden");
				ApplicationEvents::Suspending.Publish(bus, ApplicationSuspendingEvent{});
			}
			PublishState(before);
		}

		void HandleFullscreen(const Web::Record& record) {
			const bool shown = record.values[0] != 0;
			if (shown == _fullscreen) {
				return;
			}
			const WindowState before = CurrentState();
			_fullscreen = shown;
			// request cancelled by browser's exit (Escape) too
			if (_window) {
				_window->fullscreenWanted = shown;
			}
			SLT_LOG_INFO("Platform", "{}", shown ? "the page went fullscreen" : "the page left fullscreen");
			PublishState(before);
		}

		void HandlePointerLock(const Web::Record& record) {
			const bool locked = record.values[0] != 0;
			const bool wanted = _window && IsLockMode(_window->cursorMode);
			InputInternal::SetRawDeltaActive(locked);
			if (!locked && wanted && !_lockLost) {
				SLT_LOG_INFO("Platform", "the browser released the pointer lock (locked again at the next key press/click)");
			}
			if (!locked && wanted) {
				InputInternal::ReleaseHeldInput(_window->self, InputInternal::GetState().mouseScreenPos);
			}
			_lockLost = wanted && !locked;
		}

		void HandleRefused(const Web::Record& record) {
			const i32 request = record.values[0];
			if (request <= 0 || request >= 32 || (_refusalsLogged & (1u << request)) != 0) {
				return;
			}
			_refusalsLogged |= 1u << request;
			std::string_view what = "a request";
			switch (static_cast<Web::PageRequest>(request)) {
			case Web::PageRequest::EnterFullscreen:
			case Web::PageRequest::ExitFullscreen:
				what = "fullscreen";
				break;
			case Web::PageRequest::LockPointer:
			case Web::PageRequest::UnlockPointer:
				what = "the pointer lock";
				break;
			case Web::PageRequest::WriteClipboard:
				what = "a clipboard write";
				break;
			case Web::PageRequest::OpenURL:
				what = "opening a link";
				break;
			}
			SLT_LOG_INFO("Platform", "{} waits for the next key press/click (browsers require a user action)", what);
		}

		void HandleKey(const Web::Record& record) {
			if (!_window) {
				return;
			}
			char code[Web::CODE_WORDS * sizeof(i32) + 1] = {};
			std::memcpy(code, record.values, Web::CODE_WORDS * sizeof(i32));
			const char32_t produced = static_cast<char32_t>(record.values[Web::CODE_WORDS]);
			const bool down = (record.flags & static_cast<u32>(Web::InputFlag::Down)) != 0;
			InputEvent event;
			event.type = down ? InputEventType::KeyDown : InputEventType::KeyUp;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = InputInternal::GetState().mouseScreenPos;
			event.key = Web::KeyFromEvent(code, produced);
			event.scancode = Web::ScancodeFromCode(code);
			event.repeat = down && (record.flags & static_cast<u32>(Web::InputFlag::Repeat)) != 0;
			if (event.key != Key::Unknown) {
				InputInternal::PushEvent(event);
			}
			// AltGr reports Ctrl+Alt and types
			const KeyMod mods = InputInternal::CurrentMods();
			const bool command = HasFlag(mods, KeyMod::Super) || (HasFlag(mods, KeyMod::Ctrl) && !HasFlag(mods, KeyMod::Alt));
			if (!down || produced < 0x20 || produced == 0x7F || command) {
				return;
			}
			InputEvent text;
			text.type = InputEventType::Text;
			text.window = _window->self;
			text.mods = mods;
			text.codepoint = produced;
			InputInternal::PushEvent(text);
		}

		bool ButtonOf(i32 domButton, MouseButton& out) {
			switch (domButton) {
			case 0:
				out = MouseButton::Left;
				return true;
			case 1:
				out = MouseButton::Middle;
				return true;
			case 2:
				out = MouseButton::Right;
				return true;
			case 3:
				out = MouseButton::X1;
				return true;
			case 4:
				out = MouseButton::X2;
				return true;
			default:
				return false;
			}
		}

		void EnterMouse(Vec2I positionPx) {
			if (_mouseInside) {
				return;
			}
			_mouseInside = true;
			InputEvent enter;
			enter.type = InputEventType::MouseEnter;
			enter.window = _window->self;
			enter.mods = InputInternal::CurrentMods();
			enter.mousePosPx = positionPx;
			InputInternal::PushEvent(enter);
		}

		void HandlePointerLeave() {
			if (!_window || !_mouseInside) {
				return;
			}
			_mouseInside = false;
			InputEvent event;
			event.type = InputEventType::MouseLeave;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = InputInternal::GetState().mouseScreenPos;
			InputInternal::PushEvent(event);
		}

		void PushTouch(InputEventType type, const Web::Record& record) {
			InputEvent event;
			event.type = type;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = Vec2I{record.values[0], record.values[1]};
			event.touchId = static_cast<u32>(record.values[2]);
			event.pressure = record.axes[0];
			InputInternal::PushEvent(event);
		}

		void ReconcileMouseButtons(i32 buttonsMask, Vec2I posPx) {
			if (!_window) {
				return;
			}
			const InputInternal::State& state = InputInternal::GetState();
			for (u8 i = 0; i < static_cast<u8>(MouseButton::Count); ++i) {
				if (!state.mouseDown[i] || (buttonsMask & (1 << i)) != 0) {
					continue;
				}
				InputEvent event;
				event.type = InputEventType::MouseUp;
				event.window = _window->self;
				event.mods = InputInternal::CurrentMods();
				event.mousePosPx = posPx;
				event.button = static_cast<MouseButton>(i);
				InputInternal::PushEvent(event);
			}
		}

		void HandlePointerMove(const Web::Record& record) {
			if (!_window) {
				return;
			}
			if (static_cast<Web::PointerType>(record.values[3]) != Web::PointerType::Mouse) {
				PushTouch(InputEventType::TouchMove, record);
				return;
			}
			const bool hasButtons = (record.flags & static_cast<u32>(Web::InputFlag::Buttons)) != 0;
			if (InputInternal::GetState().rawDeltaActive) {
				if (hasButtons) {
					ReconcileMouseButtons(record.values[4], InputInternal::GetState().mouseScreenPos);
				}
				InputInternal::AddRawMouseDelta(Vec2(record.axes[1], record.axes[2]));
				return;
			}
			const Vec2I posPx{record.values[0], record.values[1]};
			EnterMouse(posPx);
			if (hasButtons) {
				ReconcileMouseButtons(record.values[4], posPx);
			}
			InputEvent event;
			event.type = InputEventType::MouseMove;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = posPx;
			InputInternal::SetMouseScreenPosition(event.mousePosPx);
			InputInternal::PushEvent(event);
		}

		void HandlePointerButton(const Web::Record& record) {
			if (!_window) {
				return;
			}
			const auto action = static_cast<Web::PointerAction>(record.values[5]);
			if (static_cast<Web::PointerType>(record.values[3]) != Web::PointerType::Mouse) {
				PushTouch(action == Web::PointerAction::Down ? InputEventType::TouchDown
						  : action == Web::PointerAction::Up ? InputEventType::TouchUp
															 : InputEventType::TouchCancel,
						  record);
				return;
			}
			if (action == Web::PointerAction::Down && _lockLost) {
				return;
			}
			InputEvent event;
			if (!ButtonOf(record.values[4], event.button)) {
				return;
			}
			const bool locked = InputInternal::GetState().rawDeltaActive;
			if (!locked) {
				EnterMouse(Vec2I{record.values[0], record.values[1]});
			}
			event.type = action == Web::PointerAction::Down ? InputEventType::MouseDown : InputEventType::MouseUp;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = locked ? InputInternal::GetState().mouseScreenPos : Vec2I{record.values[0], record.values[1]};
			if (!locked) {
				InputInternal::SetMouseScreenPosition(event.mousePosPx);
			}
			InputInternal::PushEvent(event);
		}

		void HandleWheel(const Web::Record& record) {
			if (!_window) {
				return;
			}
			const i32 mode = record.values[2];
			const f32 notches = mode == WHEEL_PIXEL_MODE ? 1.0f / WHEEL_PIXELS_PER_NOTCH : mode == WHEEL_LINE_MODE ? 1.0f / WHEEL_LINES_PER_NOTCH
																												   : 1.0f;
			InputEvent event;
			event.type = InputEventType::MouseWheel;
			event.window = _window->self;
			event.mods = InputInternal::CurrentMods();
			event.mousePosPx = Vec2I{record.values[0], record.values[1]};
			// browser's +y scrolls down, engine's +y is a notch up
			event.wheel = Vec2(record.axes[0] * notches, -record.axes[1] * notches);
			InputInternal::PushEvent(event);
		}

		void HandleTextState(const Web::Record& record) {
			TextInputState state;
			if (char* text = reinterpret_cast<char*>(static_cast<uintptr_t>(static_cast<u32>(record.values[0])))) {
				state.text.assign(text, static_cast<size_t>(std::max(record.values[1], 0)));
				std::free(text);
			}
			state.selectionStart = static_cast<u32>(std::max(record.values[2], 0));
			state.selectionEnd = static_cast<u32>(std::max(record.values[3], 0));
			state.composingStart = record.values[4];
			state.composingEnd = record.values[5];
			TextInputInternal::Deliver(state, record.flags);
		}

		void HandleRecord(const Web::Record& record) {
			switch (record.kind) {
			case Web::RecordKind::Visibility:
				HandleVisibility(record);
				break;
			case Web::RecordKind::Focus:
				_pageFocused = record.values[0] != 0;
				SLT_LOG_INFO("Application", "page focus {}", _pageFocused ? "gained" : "lost");
				if (!_pageFocused && _window) {
					InputInternal::ReleaseHeldInput(_window->self, InputInternal::GetState().mouseScreenPos);
				}
				break;
			case Web::RecordKind::Fullscreen:
				HandleFullscreen(record);
				break;
			case Web::RecordKind::PointerLock:
				HandlePointerLock(record);
				break;
			case Web::RecordKind::Insets:
				Platform::Services::PostInsets({record.values[0], record.values[1], record.values[2], record.values[3]});
				break;
			case Web::RecordKind::Refused:
				HandleRefused(record);
				break;
			case Web::RecordKind::Key:
				HandleKey(record);
				break;
			case Web::RecordKind::PointerMove:
				HandlePointerMove(record);
				break;
			case Web::RecordKind::PointerButton:
				HandlePointerButton(record);
				break;
			case Web::RecordKind::Wheel:
				HandleWheel(record);
				break;
			case Web::RecordKind::PointerLeave:
				HandlePointerLeave();
				break;
			case Web::RecordKind::TextState:
				HandleTextState(record);
				break;
			case Web::RecordKind::TextSubmit:
				TextInputInternal::Submit();
				break;
			case Web::RecordKind::Size:
			case Web::RecordKind::Refresh:
				HandleRefresh(record);
				break;
			case Web::RecordKind::None:
				break;
			}
		}

	} // anonymous namespace

} // namespace Shalltear

namespace Shalltear::WindowBackend {

	void Initialize() {
	}

	void Terminate() {
	}

	bool CreateNative(Window& window, const WindowDesc& desc) {
		if (_window) {
			SLT_LOG_ERROR("Platform", "the canvas is the page's only window");
			return false;
		}
		int canvasWidth = 0;
		int canvasHeight = 0;
		if (emscripten_get_canvas_element_size(CANVAS_SELECTOR, &canvasWidth, &canvasHeight) != EMSCRIPTEN_RESULT_SUCCESS) {
			SLT_LOG_ERROR("Platform", "the page has no canvas '{}' for a window", CANVAS_SELECTOR);
			return false;
		}
		Vec2I sizePx = _pageSizePx;
		Web::Record latest;
		if (Web::GetRing().FindLatest(Web::RecordKind::Size, latest)) {
			ApplyScale(latest.axes[0]);
			if (IsSize(Vec2I{latest.values[0], latest.values[1]})) {
				sizePx = Vec2I{latest.values[0], latest.values[1]};
			}
		}
		if (!IsSize(sizePx)) {
			sizePx = Vec2I{canvasWidth, canvasHeight};
		}

		auto* impl = New<Window::Impl>(MemTag::Platform);
		impl->self = Handle<Window>(&window);
		impl->title = desc.title;
		impl->sizePx = sizePx;
		impl->fullscreenWanted = _fullscreen;
		WindowInternalAccess::GetImpl(window) = impl;
		_window = impl;
		_lockLost = false;
		_mouseInside = false;
		_refusalsLogged = 0;
		emscripten_set_canvas_element_size(CANVAS_SELECTOR, sizePx.x, sizePx.y);
		SetBounds(sizePx);
		return true;
	}

	void DestroyNative(Window& window) {
		Window::Impl* impl = WindowInternalAccess::GetImpl(window);
		if (!impl) {
			return;
		}
		if (impl->fullscreenWanted) {
			ShalltearHostRequest(static_cast<i32>(Web::PageRequest::ExitFullscreen));
		}
		if (IsLockMode(impl->cursorMode)) {
			ShalltearHostRequest(static_cast<i32>(Web::PageRequest::UnlockPointer));
		}
		if (_window == impl) {
			_window = nullptr;
			_lockLost = false;
		}
		WindowInternalAccess::GetImpl(window) = nullptr;
		Delete(impl);
	}

	void Pump() {
		std::array<Web::Record, DRAIN_BATCH> batch;
		Web::Record size;
		for (u32 drained = 0; drained < Web::RING_CAPACITY; drained += DRAIN_BATCH) {
			const size_t count = Web::GetRing().Drain(batch);
			for (size_t i = 0; i < count; ++i) {
				if (batch[i].kind == Web::RecordKind::Size) {
					size = batch[i];
				} else {
					HandleRecord(batch[i]);
				}
			}
			if (count < batch.size()) {
				break;
			}
		}
		// only newest applied (window made in between already sized)
		if (size.kind == Web::RecordKind::Size) {
			HandleSize(size);
		}
		// focus may arrive before window creation, lost lock treated as lost focus
		const bool focused = _pageFocused && !_lockLost;
		if (_window && _window->focused != focused) {
			SetFocus(focused);
		}
	}

	void Wait(f64 timeoutSeconds) {
		Web::GetRing().Wait(timeoutSeconds);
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

	bool SetClipboardText(std::string_view utf8) {
		const str text(utf8);
		return ShalltearHostRequestText(static_cast<i32>(Web::PageRequest::WriteClipboard), text.c_str()) != 0;
	}

	str GetClipboardText() {
		if (char* pasted = ShalltearHostPastedText()) {
			str text(pasted);
			std::free(pasted);
			return text;
		}
		// a late answer of an earlier read
		std::free(TakeClipboardAnswer());
		ShalltearHostReadClipboard(reinterpret_cast<i32*>(&_clipboardAnswer));
		const f64 deadline = emscripten_get_now() + CLIPBOARD_WAIT_MS;
		for (f64 left = CLIPBOARD_WAIT_MS; _clipboardAnswer.load() == 0 && left > 0.0; left = deadline - emscripten_get_now()) {
			emscripten_futex_wait(reinterpret_cast<volatile void*>(&_clipboardAnswer), 0, left);
		}
		char* answer = TakeClipboardAnswer();
		if (!answer) {
			return {};
		}
		str text(answer);
		std::free(answer);
		return text;
	}

} // namespace Shalltear::WindowBackend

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
		WindowPlacement placement;
		if (_impl) {
			placement.clientSize = _impl->sizePx;
			placement.state = CurrentState();
		}
		return placement;
	}

	void Window::SetPlacement(const WindowPlacement& placement) {
		const bool wanted = placement.state == WindowState::Fullscreen;
		if (!_impl || wanted == _impl->fullscreenWanted) {
			return;
		}
		_impl->fullscreenWanted = wanted;
		ShalltearHostRequest(static_cast<i32>(wanted ? Web::PageRequest::EnterFullscreen : Web::PageRequest::ExitFullscreen));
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
		return _impl && !_hidden;
	}

	bool Window::IsFocused() const {
		return _impl && _impl->focused;
	}

	bool Window::IsMinimized() const {
		return _impl && _hidden;
	}

	bool Window::IsMaximized() const {
		return false;
	}

	void Window::SetTitle(std::string_view title) {
		if (!_impl) {
			return;
		}
		_impl->title = str(title);
		ShalltearHostSetTitle(_impl->title.c_str());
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
		if (!_impl || cursor >= SystemCursor::Count) {
			return;
		}
		_impl->cursor = cursor;
		ShowCursor(*_impl);
	}

	SystemCursor Window::GetCursor() const {
		return _impl ? _impl->cursor : SystemCursor::Arrow;
	}

	void Window::SetCursorMode(CursorMode mode) {
		if (!_impl || _impl->cursorMode == mode) {
			return;
		}
		const bool locked = IsLockMode(_impl->cursorMode);
		_impl->cursorMode = mode;
		if (IsLockMode(mode) != locked) {
			_lockLost = false;
			ShalltearHostRequest(static_cast<i32>(locked ? Web::PageRequest::UnlockPointer : Web::PageRequest::LockPointer));
		}
		ShowCursor(*_impl);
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
		if (_impl) {
			handle.system = NativeWindowSystem::Web;
			handle.window = const_cast<char*>(CANVAS_SELECTOR);
		}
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
