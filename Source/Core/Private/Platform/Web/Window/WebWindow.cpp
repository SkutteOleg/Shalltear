#include "Window/WindowInternal.h"

#include "Input/InputInternal.h"
#include "Platform/Posix/PosixSleep.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <array>

#include <emscripten/html5.h>

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		Vec2I sizePx{};
		Vec2I renderSize{};
		bool focused = false;
		bool vsyncHint = true;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		constexpr u64 DISPLAY_ID = 1;
		constexpr size_t DRAIN_BATCH = 64;
		// must match ShalltearPage.js + Web.cmake's hand-over
		constexpr const char* CANVAS_SELECTOR = "#canvas";
		MonitorInfo _display{DISPLAY_ID, "Display", {}, {}, 1.0f, true, 0.0f};
		Window::Impl* _window = nullptr;
		Vec2I _pageSizePx{};
		bool _hidden = false;
		bool _pageFocused = false;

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
			_hidden = !visible;
			WindowInternal::GetState().suspended = _hidden;
			EventBus& bus = EventBus::GetGlobal();
			if (visible) {
				SLT_LOG_INFO("Application", "{}", transition ? "page shown from the back/forward cache" : "page shown");
				ApplicationEvents::Resumed.Publish(bus, ApplicationResumedEvent{});
			} else {
				SLT_LOG_INFO("Application", "{}", transition ? "page hidden by a navigation" : "page hidden");
				ApplicationEvents::Suspending.Publish(bus, ApplicationSuspendingEvent{});
			}
			if (_window) {
				WindowEvents::StateChanged.Publish(bus, WindowStateEvent{_window->self, visible ? WindowState::Normal : WindowState::Minimized});
			}
		}

		void HandleRecord(const Web::Record& record) {
			switch (record.kind) {
			case Web::RecordKind::Visibility:
				HandleVisibility(record);
				break;
			case Web::RecordKind::Focus:
				_pageFocused = record.values[0] != 0;
				SLT_LOG_INFO("Application", "page focus {}", _pageFocused ? "gained" : "lost");
				break;
			case Web::RecordKind::Size:
			case Web::RecordKind::Refresh:
				HandleRefresh(record);
				break;
			case Web::RecordKind::PointerMove:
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
		WindowInternalAccess::GetImpl(window) = impl;
		_window = impl;
		emscripten_set_canvas_element_size(CANVAS_SELECTOR, sizePx.x, sizePx.y);
		SetBounds(sizePx);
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
		// focus may arrive before window creation
		if (_window && _window->focused != _pageFocused) {
			SetFocus(_pageFocused);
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

	bool SetClipboardText(std::string_view) {
		return false;
	}

	str GetClipboardText() {
		return {};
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
