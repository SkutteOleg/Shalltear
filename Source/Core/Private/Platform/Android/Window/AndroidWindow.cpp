#include "Window/WindowInternal.h"

#include "Platform/LinuxKernel/LinuxSleep.h"

namespace Shalltear::WindowBackend {

	void Initialize() {
	}

	void Terminate() {
	}

	bool CreateNative(Window&, const WindowDesc&) {
		return false;
	}

	void DestroyNative(Window&) {
	}

	void Pump() {
	}

	void Wait(f64 timeoutSeconds) {
		if (timeoutSeconds > 0.0) {
			Platform::SleepFor(timeoutSeconds);
		}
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
		return {};
	}

	void Window::SetClientSize(Vec2I) {
	}

	Vec2I Window::GetPosition() const {
		return {};
	}

	void Window::SetPosition(Vec2I) {
	}

	RectI Window::GetRect() const {
		return {};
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
		return false;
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

	void Window::SetTitle(std::string_view) {
	}

	void Window::SetIcon(std::span<const WindowIconImage>) {
	}

	str Window::GetTitle() const {
		return {};
	}

	WindowFlags Window::GetFlags() const {
		return WindowFlags::None;
	}

	void Window::SetCursor(SystemCursor) {
	}

	SystemCursor Window::GetCursor() const {
		return SystemCursor::Arrow;
	}

	void Window::SetCursorMode(CursorMode) {
	}

	CursorMode Window::GetCursorMode() const {
		return CursorMode::Normal;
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

	void Window::SetVSyncHint(bool) {
	}

	bool Window::GetVSyncHint() const {
		return false;
	}

} // namespace Shalltear
