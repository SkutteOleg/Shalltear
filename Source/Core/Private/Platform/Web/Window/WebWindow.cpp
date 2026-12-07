#include "Window/WindowInternal.h"

#include "Platform/Posix/PosixSleep.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/NativeWindow.h"

#include <array>

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		Vec2I sizePx{};
		Vec2I renderSize{};
		bool vsyncHint = true;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		constexpr u64 DISPLAY_ID = 1;
		constexpr size_t DRAIN_BATCH = 64;
		MonitorInfo _display{DISPLAY_ID, "Display", {}, {}, 1.0f, true, 0.0f};
		bool _hidden = false;
		bool _pageFocused = false;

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

	bool CreateNative(Window&, const WindowDesc&) {
		return false;
	}

	void DestroyNative(Window& window) {
		Window::Impl* impl = WindowInternalAccess::GetImpl(window);
		if (!impl) {
			return;
		}
		WindowInternalAccess::GetImpl(window) = nullptr;
		Delete(impl);
	}

	void Pump() {
		std::array<Web::Record, DRAIN_BATCH> batch;
		for (u32 drained = 0; drained < Web::RING_CAPACITY; drained += DRAIN_BATCH) {
			const size_t count = Web::GetRing().Drain(batch);
			for (size_t i = 0; i < count; ++i) {
				HandleRecord(batch[i]);
			}
			if (count < batch.size()) {
				break;
			}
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
		return _impl != nullptr;
	}

	bool Window::IsFocused() const {
		return false;
	}

	bool Window::IsMinimized() const {
		return false;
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
		return {};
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
