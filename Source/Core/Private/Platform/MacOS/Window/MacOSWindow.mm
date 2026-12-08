#include "Platform/Posix/PosixSleep.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Window/WindowSystem.h"

namespace Shalltear {

	struct Window::Impl {
		str title = "Shalltear";
		Vec2I position = {0, 0};
		Vec2I clientSize = {1280, 720};
		WindowFlags flags = WindowFlags::None;
		WindowState state = WindowState::Normal;
		SystemCursor cursor = SystemCursor::Arrow;
		CursorMode cursorMode = CursorMode::Normal;
		Window::HitTestFn hitTest = nullptr;
		void* hitTestUser = nullptr;
		Vec2I renderSizeOverride = {0, 0};
		bool visible = false;
		bool focused = false;
		bool vsyncHint = true;
	};

	namespace {

		str _clipboard;

		MonitorInfo FallbackMonitor() {
			MonitorInfo info;
			info.id = 1;
			info.name = "Display";
			info.bounds = {0, 0, 1920, 1080};
			info.workArea = {0, 0, 1920, 1080};
			info.scale = 1.0f;
			info.refreshRate = 60.0f;
			info.primary = true;
			return info;
		}

	} // anonymous namespace

	Vec2I Window::GetClientSize() const {
		return _impl ? _impl->clientSize : Vec2I{0, 0};
	}

	void Window::SetClientSize(Vec2I sizePx) {
		if (_impl) {
			_impl->clientSize = sizePx;
		}
	}

	Vec2I Window::GetPosition() const {
		return _impl ? _impl->position : Vec2I{0, 0};
	}

	void Window::SetPosition(Vec2I posPx) {
		if (_impl) {
			_impl->position = posPx;
		}
	}

	RectI Window::GetRect() const {
		return _impl ? RectI{_impl->position, _impl->clientSize} : RectI{};
	}

	f32 Window::GetContentScale() const {
		return 1.0f;
	}

	Vec2I Window::ClientToScreen(Vec2I clientPx) const {
		return _impl ? Vec2I{_impl->position.x + clientPx.x, _impl->position.y + clientPx.y} : clientPx;
	}

	Vec2I Window::ScreenToClient(Vec2I screenPx) const {
		return _impl ? Vec2I{screenPx.x - _impl->position.x, screenPx.y - _impl->position.y} : screenPx;
	}

	const MonitorInfo& Window::GetMonitor() const {
		static const MonitorInfo FALLBACK = FallbackMonitor();
		const auto monitors = WindowSystem::GetMonitors();
		return monitors.empty() ? FALLBACK : monitors[0];
	}

	WindowPlacement Window::GetPlacement() const {
		WindowPlacement out;
		if (_impl) {
			out.position = _impl->position;
			out.clientSize = _impl->clientSize;
			out.state = _impl->state;
		}
		return out;
	}

	void Window::SetPlacement(const WindowPlacement& placement) {
		if (_impl) {
			_impl->position = placement.position;
			_impl->clientSize = placement.clientSize;
			_impl->state = placement.state;
		}
	}

	void Window::Show() {
		if (_impl) {
			_impl->visible = true;
		}
	}

	void Window::Hide() {
		if (_impl) {
			_impl->visible = false;
			_impl->focused = false;
		}
	}

	void Window::Minimize() {
		if (_impl) {
			_impl->state = WindowState::Minimized;
		}
	}

	void Window::Maximize() {
		if (_impl) {
			_impl->state = WindowState::Maximized;
		}
	}

	void Window::Restore() {
		if (_impl) {
			_impl->state = WindowState::Normal;
		}
	}

	void Window::Focus() {
		if (_impl) {
			_impl->focused = true;
		}
	}

	bool Window::IsVisible() const {
		return _impl && _impl->visible;
	}

	bool Window::IsFocused() const {
		return _impl && _impl->focused;
	}

	bool Window::IsMinimized() const {
		return _impl && _impl->state == WindowState::Minimized;
	}

	bool Window::IsMaximized() const {
		return _impl && _impl->state == WindowState::Maximized;
	}

	void Window::SetTitle(std::string_view utf8) {
		if (_impl) {
			_impl->title = str(utf8);
		}
	}

	str Window::GetTitle() const {
		return _impl ? _impl->title : str();
	}

	void Window::SetIcon(std::span<const WindowIconImage>) {
	}

	WindowFlags Window::GetFlags() const {
		return _impl ? _impl->flags : WindowFlags::None;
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

	void Window::SetHitTestCallback(HitTestFn fn, void* user) {
		if (_impl) {
			_impl->hitTest = fn;
			_impl->hitTestUser = user;
		}
	}

	NativeWindowHandle Window::GetNativeHandle() const {
		NativeWindowHandle handle;
		handle.system = NativeWindowSystem::Cocoa;
		return handle;
	}

	void Window::SetVSyncHint(bool on) {
		if (_impl) {
			_impl->vsyncHint = on;
		}
	}

	bool Window::GetVSyncHint() const {
		return !_impl || _impl->vsyncHint;
	}

	namespace WindowInternal {

		void SetRenderSize(Window& window, Vec2I sizePx) {
			if (auto* impl = WindowInternalAccess::GetImpl(window)) {
				impl->renderSizeOverride = sizePx;
			}
		}

		Vec2I GetRenderSizeOverride(const Window& window) {
			if (const auto* impl = WindowInternalAccess::GetImpl(window)) {
				return impl->renderSizeOverride;
			}
			return {0, 0};
		}

	} // namespace WindowInternal

	namespace WindowBackend {

		void Initialize() {
		}

		void Terminate() {
			_clipboard.clear();
		}

		bool CreateNative(Window&, const WindowDesc&) {
			return false;
		}

		void DestroyNative(Window& window) {
			if (auto*& impl = WindowInternalAccess::GetImpl(window)) {
				Delete(impl);
				impl = nullptr;
			}
		}

		void Pump() {
		}

		void Wait(f64 timeoutSeconds) {
			if (timeoutSeconds > 0.0) {
				Platform::SleepFor(timeoutSeconds);
			}
		}

		void Sleep(f64 seconds) {
			Platform::SleepFor(seconds);
		}

		void EnumerateMonitors(Vector<MonitorInfo>& outMonitors) {
			outMonitors.clear();
			outMonitors.push_back(FallbackMonitor());
		}

		void EnumerateDisplayModes(u64, Vector<WindowInternal::DisplayMode>& outModes) {
			outModes.clear();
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
			_clipboard = str(utf8);
			return true;
		}

		str GetClipboardText() {
			return _clipboard;
		}

	} // namespace WindowBackend

} // namespace Shalltear
