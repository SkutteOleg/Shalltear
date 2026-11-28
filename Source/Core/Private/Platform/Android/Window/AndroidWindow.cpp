#include "Window/WindowInternal.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/LinuxKernel/LinuxSleep.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <vector>

#include <android/native_window.h>

namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		str title;
		ANativeWindow* surface = nullptr;
		Vec2I sizePx{};
		bool focused = false;
		bool vsyncHint = true;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
	};

	namespace {

		// TRIM_MEMORY_RUNNING_CRITICAL and TRIM_MEMORY_COMPLETE of ComponentCallbacks2
		constexpr i32 TRIM_RUNNING_CRITICAL = 15;
		constexpr i32 TRIM_COMPLETE = 80;

		Window::Impl* _window = nullptr;

		void TakeSurface(void* pointer, Vec2I sizePx) {
			ANativeWindow* surface = static_cast<ANativeWindow*>(pointer);
			if (!_window) {
				if (surface) {
					::ANativeWindow_release(surface);
				}
				return;
			}
			if (_window->surface) {
				::ANativeWindow_release(_window->surface);
			}
			_window->surface = surface;
			_window->sizePx = sizePx;
		}

		void ReleaseSurface() {
			if (_window && _window->surface) {
				::ANativeWindow_release(_window->surface);
				_window->surface = nullptr;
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
			} else if (state.focused == _window->self) {
				state.focused = nullptr;
			}
			WindowEvents::Focus.Publish(EventBus::GetGlobal(), WindowFocusEvent{_window->self, focused});
		}

		void HandleRecord(const Android::Record& record) {
			EventBus& bus = EventBus::GetGlobal();
			switch (record.kind) {
			case Android::RecordKind::Start:
				SLT_LOG_INFO("Application", "activity started");
				break;
			case Android::RecordKind::Resume:
				SLT_LOG_INFO("Application", "activity resumed");
				ApplicationEvents::Resumed.Publish(bus, ApplicationResumedEvent{});
				break;
			case Android::RecordKind::Pause:
				SLT_LOG_INFO("Application", "activity paused");
				ApplicationEvents::Suspending.Publish(bus, ApplicationSuspendingEvent{});
				break;
			case Android::RecordKind::Stop:
				SLT_LOG_INFO("Application", "activity stopped");
				break;
			case Android::RecordKind::Destroy:
				SLT_LOG_INFO("Application", "activity destroyed{}", record.value ? " (finishing)" : "");
				if (record.value && _window) {
					WindowEvents::CloseRequested.Publish(bus, WindowCloseRequestedEvent{_window->self});
				}
				break;
			case Android::RecordKind::Focus:
				SLT_LOG_INFO("Application", "focus {}", record.value ? "gained" : "lost");
				SetFocus(record.value != 0);
				break;
			case Android::RecordKind::TrimMemory:
				SLT_LOG_INFO("Application", "memory trim level {}", record.value);
				if (record.value == TRIM_RUNNING_CRITICAL || record.value >= TRIM_COMPLETE) {
					ApplicationEvents::MemoryLow.Publish(bus, ApplicationMemoryLowEvent{});
				}
				break;
			case Android::RecordKind::Configuration:
				SLT_LOG_INFO("Application", "configuration changed");
				break;
			case Android::RecordKind::Back:
				SLT_LOG_INFO("Application", "back");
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
		return true;
	}

	void DestroyNative(Window& window) {
		Window::Impl* impl = WindowInternalAccess::GetImpl(window);
		if (!impl) {
			return;
		}
		if (impl->surface) {
			::ANativeWindow_release(impl->surface);
		}
		if (_window == impl) {
			_window = nullptr;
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
		return 1.0f;
	}

	Vec2I Window::ClientToScreen(Vec2I clientPx) const {
		return clientPx;
	}

	Vec2I Window::ScreenToClient(Vec2I screenPx) const {
		return screenPx;
	}

	const MonitorInfo& Window::GetMonitor() const {
		static const MonitorInfo fallback{};
		return fallback;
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
		if (_impl) {
			_impl->cursorMode = mode;
		}
	}

	CursorMode Window::GetCursorMode() const {
		return _impl ? _impl->cursorMode : CursorMode::Normal;
	}

	void Window::SetHitTestCallback(HitTestFn, void*) {
	}

	void WindowInternal::SetRenderSize(Window&, Vec2I) {
	}

	Vec2I WindowInternal::GetRenderSizeOverride(const Window&) {
		return {};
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
