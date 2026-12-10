#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <cmath>

namespace Shalltear {

	namespace MacOS {

		void ApplySizeConstraints(Window::Impl& impl, bool fullscreen) {
			if (!impl.nsWindow) {
				return;
			}
			const f32 scale = impl.scale > 0.0f ? impl.scale : 1.0f;
			if (fullscreen) {
				impl.nsWindow.contentMinSize = NSMakeSize(1, 1);
				impl.nsWindow.contentMaxSize = NSMakeSize(FLT_MAX, FLT_MAX);
				return;
			}
			if (impl.minClientSize.x > 0 && impl.minClientSize.y > 0) {
				impl.nsWindow.contentMinSize = NSMakeSize(static_cast<CGFloat>(impl.minClientSize.x) / scale,
														  static_cast<CGFloat>(impl.minClientSize.y) / scale);
			} else {
				impl.nsWindow.contentMinSize = NSMakeSize(1, 1);
			}
			if (impl.maxClientSize.x > 0 && impl.maxClientSize.y > 0) {
				impl.nsWindow.contentMaxSize = NSMakeSize(static_cast<CGFloat>(impl.maxClientSize.x) / scale,
														  static_cast<CGFloat>(impl.maxClientSize.y) / scale);
			} else {
				impl.nsWindow.contentMaxSize = NSMakeSize(FLT_MAX, FLT_MAX);
			}
		}

		void SyncApplicationPresentationOptions() {
			if (!NSApp) {
				return;
			}
			bool anyVisibleFullscreen = false;
			for (Window* window : WindowInternal::GetState().windows) {
				if (!window) {
					continue;
				}
				const Window::Impl* impl = WindowInternalAccess::GetImpl(*window);
				if (impl && !impl->destroying && impl->visible && impl->state == WindowState::Fullscreen) {
					anyVisibleFullscreen = true;
					break;
				}
			}
			const NSApplicationPresentationOptions wanted =
				anyVisibleFullscreen ? (NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar)
									 : NSApplicationPresentationDefault;
			if (NSApp.presentationOptions != wanted) {
				[NSApp setPresentationOptions:wanted];
			}
		}

	} // namespace MacOS

	namespace {

		NSWindowStyleMask StyleMaskForFlags(WindowFlags flags) {
			if (HasFlag(flags, WindowFlags::Borderless)) {
				return NSWindowStyleMaskBorderless;
			}
			NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
			if (HasFlag(flags, WindowFlags::Resizable)) {
				mask |= NSWindowStyleMaskResizable;
			}
			return mask;
		}

		NSScreen* ScreenForWindow(const Window::Impl& impl) {
			if (impl.nsWindow && impl.nsWindow.screen) {
				return impl.nsWindow.screen;
			}
			NSArray<NSScreen*>* screens = [NSScreen screens];
			return screens.count > 0 ? screens[0] : nil;
		}

		const MonitorInfo& MonitorForWindow(const Window::Impl& impl) {
			static const MonitorInfo Fallback = MacOS::MonitorInfoFromScreen(nil, true);
			const auto monitors = WindowSystem::GetMonitors();
			if (monitors.empty()) {
				return Fallback;
			}
			if (NSScreen* screen = ScreenForWindow(impl)) {
				NSNumber* screenNum = screen.deviceDescription[@"NSScreenNumber"];
				if (screenNum) {
					const u64 displayId = static_cast<u64>(screenNum.unsignedIntValue);
					for (const MonitorInfo& info : monitors) {
						if (info.id == displayId) {
							return info;
						}
					}
				}
			}
			return monitors[0];
		}

		NSRect FrameForPositionAndClient(NSWindow* nsWindow, NSWindowStyleMask styleMask, Vec2I topLeftPx, Vec2I clientSizePx, f32 scale) {
			const f32 safeScale = scale > 0.0f ? scale : 1.0f;
			const NSRect contentPt = NSMakeRect(0, 0, static_cast<CGFloat>(clientSizePx.x) / safeScale,
												static_cast<CGFloat>(clientSizePx.y) / safeScale);
			const NSRect outerSizePt = nsWindow ? [nsWindow frameRectForContentRect:contentPt]
												: [NSWindow frameRectForContentRect:contentPt styleMask:styleMask];
			const Vec2I outerPx{static_cast<i32>(std::lround(outerSizePt.size.width * safeScale)),
								static_cast<i32>(std::lround(outerSizePt.size.height * safeScale))};
			const NSPoint origin = MacOS::TopLeftPxToCocoaOrigin(topLeftPx, outerPx, safeScale);
			return NSMakeRect(origin.x, origin.y, outerSizePt.size.width, outerSizePt.size.height);
		}

		void SetFrameAndSync(Window::Impl& impl, NSRect framePt, bool publishEvents) {
			if (!impl.nsWindow) {
				return;
			}
			const bool prevSuppress = impl.suppressMoveResize;
			impl.suppressMoveResize = true;
			[impl.nsWindow setFrame:framePt display:impl.visible ? YES : NO];
			impl.suppressMoveResize = prevSuppress;

			const f32 scale = MacOS::WindowBackingScale(impl.nsWindow);
			impl.scale = scale;
			const Vec2I newPos = MacOS::CocoaOriginToTopLeftPx(impl.nsWindow.frame, scale);
			const NSRect contentPt = [impl.nsWindow contentRectForFrameRect:impl.nsWindow.frame];
			const Vec2I newSize{std::max(0, static_cast<i32>(std::lround(contentPt.size.width * scale))),
								std::max(0, static_cast<i32>(std::lround(contentPt.size.height * scale)))};
			if (impl.metalLayer) {
				impl.metalLayer.contentsScale = scale;
				if (newSize.x > 0 && newSize.y > 0) {
					impl.metalLayer.drawableSize = CGSizeMake(newSize.x, newSize.y);
				}
			}
			const bool posChanged = newPos != impl.position;
			const bool sizeChanged = newSize != impl.clientSize;
			impl.position = newPos;
			impl.clientSize = newSize;
			if (publishEvents && impl.constructed && !impl.destroying) {
				if (sizeChanged) {
					WindowEvents::Resized.Publish(EventBus::GetGlobal(), WindowResizedEvent{impl.self, newSize, false});
				}
				if (posChanged) {
					WindowEvents::Moved.Publish(EventBus::GetGlobal(), WindowMovedEvent{impl.self, newPos});
				}
			}
		}

		void PublishStateIfChanged(Window::Impl& impl, WindowState previous) {
			if (impl.state != previous && impl.constructed && !impl.destroying) {
				WindowEvents::StateChanged.Publish(EventBus::GetGlobal(), WindowStateEvent{impl.self, impl.state});
			}
		}

		void EnterFullscreen(Window::Impl& impl, bool captureRestored = true) {
			if (!impl.nsWindow || impl.state == WindowState::Fullscreen) {
				return;
			}
			const WindowState previous = impl.state;
			if (captureRestored && previous == WindowState::Normal) {
				impl.restoredPosition = impl.position;
				impl.restoredClientSize = impl.clientSize;
			}
			impl.preFullscreenState = previous;
			if (impl.nsWindow.isMiniaturized) {
				[impl.nsWindow deminiaturize:nil];
			}
			const MonitorInfo& monitor = MonitorForWindow(impl);
			const f32 monitorScale = monitor.scale > 0.0f ? monitor.scale : impl.scale;
			MacOS::ApplySizeConstraints(impl, true);
			impl.suppressMoveResize = true;
			[impl.nsWindow setStyleMask:NSWindowStyleMaskBorderless];
			impl.suppressMoveResize = false;
			impl.state = WindowState::Fullscreen;
			SetFrameAndSync(impl, MacOS::TopLeftRectPxToCocoa(monitor.bounds, monitorScale), true);
			MacOS::SyncFullscreenNotchBackdrop(impl);
			MacOS::SyncApplicationPresentationOptions();
			PublishStateIfChanged(impl, previous);
		}

		void ExitFullscreenTo(Window::Impl& impl, WindowState targetState) {
			if (!impl.nsWindow || impl.state != WindowState::Fullscreen) {
				return;
			}
			const WindowState previous = impl.state;
			impl.state = targetState == WindowState::Maximized ? WindowState::Maximized : WindowState::Normal;
			MacOS::SyncFullscreenNotchBackdrop(impl);
			impl.suppressMoveResize = true;
			[impl.nsWindow setStyleMask:impl.windowedStyleMask];
			impl.suppressMoveResize = false;
			MacOS::ApplySizeConstraints(impl, false);
			if (targetState == WindowState::Maximized) {
				const MonitorInfo& monitor = MonitorForWindow(impl);
				const f32 monitorScale = monitor.scale > 0.0f ? monitor.scale : impl.scale;
				SetFrameAndSync(impl, MacOS::TopLeftRectPxToCocoa(monitor.workArea, monitorScale), true);
			} else {
				const NSRect restored = FrameForPositionAndClient(impl.nsWindow, impl.windowedStyleMask, impl.restoredPosition,
																  impl.restoredClientSize, impl.scale);
				SetFrameAndSync(impl, restored, true);
			}
			MacOS::SyncApplicationPresentationOptions();
			PublishStateIfChanged(impl, previous);
		}

		void EnterMaximized(Window::Impl& impl, bool captureRestored = true) {
			if (!impl.nsWindow) {
				return;
			}
			if (impl.state == WindowState::Fullscreen) {
				ExitFullscreenTo(impl, WindowState::Maximized);
				return;
			}
			if (impl.state == WindowState::Maximized) {
				return;
			}
			const WindowState previous = impl.state;
			if (captureRestored && previous == WindowState::Normal) {
				impl.restoredPosition = impl.position;
				impl.restoredClientSize = impl.clientSize;
			}
			if (impl.nsWindow.isMiniaturized) {
				[impl.nsWindow deminiaturize:nil];
			}
			const MonitorInfo& monitor = MonitorForWindow(impl);
			const f32 monitorScale = monitor.scale > 0.0f ? monitor.scale : impl.scale;
			impl.state = WindowState::Maximized;
			SetFrameAndSync(impl, MacOS::TopLeftRectPxToCocoa(monitor.workArea, monitorScale), true);
			PublishStateIfChanged(impl, previous);
		}

		void EnterNormal(Window::Impl& impl) {
			if (!impl.nsWindow) {
				return;
			}
			if (impl.state == WindowState::Fullscreen) {
				ExitFullscreenTo(impl, WindowState::Normal);
				return;
			}
			const WindowState previous = impl.state;
			if (impl.nsWindow.isMiniaturized) {
				[impl.nsWindow deminiaturize:nil];
			}
			impl.state = WindowState::Normal;
			const NSRect restored = FrameForPositionAndClient(impl.nsWindow, impl.windowedStyleMask, impl.restoredPosition,
															  impl.restoredClientSize, impl.scale);
			SetFrameAndSync(impl, restored, true);
			PublishStateIfChanged(impl, previous);
		}

		void EnterMinimized(Window::Impl& impl, bool captureRestored = true) {
			if (!impl.nsWindow || impl.state == WindowState::Minimized) {
				return;
			}
			const WindowState previous = impl.state;
			impl.preMinimizeState = previous;
			if (captureRestored && previous == WindowState::Normal) {
				impl.restoredPosition = impl.position;
				impl.restoredClientSize = impl.clientSize;
			}
			impl.state = WindowState::Minimized;
			MacOS::SyncFullscreenNotchBackdrop(impl);
			if ((impl.nsWindow.styleMask & NSWindowStyleMaskMiniaturizable) != 0 && impl.visible) {
				[impl.nsWindow miniaturize:nil];
			} else {
				[impl.nsWindow orderOut:nil];
			}
			MacOS::SyncApplicationPresentationOptions();
			PublishStateIfChanged(impl, previous);
		}

		Vec2I ClientOriginScreenPx(const Window::Impl& impl) {
			if (!impl.nsWindow) {
				return impl.position;
			}
			const NSRect contentPt = [impl.nsWindow contentRectForFrameRect:impl.nsWindow.frame];
			return MacOS::CocoaOriginToTopLeftPx(contentPt, impl.scale);
		}

	} // anonymous namespace

	Vec2I Window::GetClientSize() const {
		return _impl ? _impl->clientSize : Vec2I{0, 0};
	}

	void Window::SetClientSize(Vec2I sizePx) {
		if (!_impl || !_impl->nsWindow || sizePx.x <= 0 || sizePx.y <= 0) {
			return;
		}
		@autoreleasepool {
			if (_impl->state == WindowState::Normal) {
				_impl->restoredClientSize = sizePx;
			}
			const NSRect frame = FrameForPositionAndClient(_impl->nsWindow, _impl->nsWindow.styleMask, _impl->position, sizePx, _impl->scale);
			SetFrameAndSync(*_impl, frame, true);
		}
	}

	Vec2I Window::GetPosition() const {
		return _impl ? _impl->position : Vec2I{0, 0};
	}

	void Window::SetPosition(Vec2I posPx) {
		if (!_impl || !_impl->nsWindow) {
			return;
		}
		@autoreleasepool {
			if (_impl->state == WindowState::Normal) {
				_impl->restoredPosition = posPx;
			}
			const NSRect frame = FrameForPositionAndClient(_impl->nsWindow, _impl->nsWindow.styleMask, posPx, _impl->clientSize, _impl->scale);
			SetFrameAndSync(*_impl, frame, true);
		}
	}

	RectI Window::GetRect() const {
		if (!_impl) {
			return {};
		}
		if (!_impl->nsWindow) {
			return {_impl->position, _impl->clientSize};
		}
		@autoreleasepool {
			return MacOS::CocoaRectToTopLeftPx(_impl->nsWindow.frame, _impl->scale);
		}
	}

	f32 Window::GetContentScale() const {
		return _impl ? _impl->scale : 1.0f;
	}

	Vec2I Window::ClientToScreen(Vec2I clientPx) const {
		if (!_impl) {
			return clientPx;
		}
		const Vec2I origin = ClientOriginScreenPx(*_impl);
		return {origin.x + clientPx.x, origin.y + clientPx.y};
	}

	Vec2I Window::ScreenToClient(Vec2I screenPx) const {
		if (!_impl) {
			return screenPx;
		}
		const Vec2I origin = ClientOriginScreenPx(*_impl);
		return {screenPx.x - origin.x, screenPx.y - origin.y};
	}

	const MonitorInfo& Window::GetMonitor() const {
		if (!_impl) {
			static const MonitorInfo Fallback = MacOS::MonitorInfoFromScreen(nil, true);
			const auto monitors = WindowSystem::GetMonitors();
			return monitors.empty() ? Fallback : monitors[0];
		}
		return MonitorForWindow(*_impl);
	}

	WindowPlacement Window::GetPlacement() const {
		WindowPlacement out;
		if (_impl) {
			out.state = _impl->state;
			if (_impl->state == WindowState::Normal) {
				out.position = _impl->position;
				out.clientSize = _impl->clientSize;
			} else {
				out.position = _impl->restoredPosition;
				out.clientSize = _impl->restoredClientSize;
			}
		}
		return out;
	}

	void Window::SetPlacement(const WindowPlacement& placement) {
		if (!_impl || !_impl->nsWindow) {
			return;
		}
		@autoreleasepool {
			_impl->restoredPosition = placement.position;
			if (placement.clientSize.x > 0 && placement.clientSize.y > 0) {
				_impl->restoredClientSize = placement.clientSize;
			}
			switch (placement.state) {
			case WindowState::Fullscreen:
				EnterFullscreen(*_impl, false);
				break;
			case WindowState::Maximized:
				EnterMaximized(*_impl, false);
				break;
			case WindowState::Minimized:
				EnterMinimized(*_impl, false);
				break;
			case WindowState::Normal:
				EnterNormal(*_impl);
				break;
			}
		}
	}

	void Window::Show() {
		if (!_impl || !_impl->nsWindow) {
			return;
		}
		@autoreleasepool {
			_impl->visible = true;
			if (_impl->state == WindowState::Minimized) {
				[_impl->nsWindow deminiaturize:nil];
				_impl->state = WindowState::Normal;
			}
			[NSApp activateIgnoringOtherApps:YES];
			[_impl->nsWindow makeKeyAndOrderFront:nil];
			MacOS::SyncFullscreenNotchBackdrop(*_impl);
			MacOS::SyncApplicationPresentationOptions();
			MacOS::HandleWindowFocusChange(*_impl, true);
		}
	}

	void Window::Hide() {
		if (!_impl || !_impl->nsWindow) {
			return;
		}
		@autoreleasepool {
			_impl->visible = false;
			MacOS::SyncFullscreenNotchBackdrop(*_impl);
			if (_impl->focused) {
				MacOS::HandleWindowFocusChange(*_impl, false);
			}
			[_impl->nsWindow orderOut:nil];
			MacOS::SyncApplicationPresentationOptions();
		}
	}

	void Window::Minimize() {
		if (_impl) {
			@autoreleasepool {
				EnterMinimized(*_impl);
			}
		}
	}

	void Window::Maximize() {
		if (_impl) {
			@autoreleasepool {
				EnterMaximized(*_impl);
			}
		}
	}

	void Window::Restore() {
		if (_impl) {
			@autoreleasepool {
				if (_impl->state == WindowState::Minimized) {
					if (_impl->preMinimizeState == WindowState::Fullscreen) {
						EnterFullscreen(*_impl, false);
						return;
					}
					if (_impl->preMinimizeState == WindowState::Maximized) {
						EnterMaximized(*_impl, false);
						return;
					}
				}
				EnterNormal(*_impl);
			}
		}
	}

	void Window::Focus() {
		if (!_impl || !_impl->nsWindow) {
			return;
		}
		@autoreleasepool {
			if (!_impl->visible) {
				Show();
			}
			[NSApp activateIgnoringOtherApps:YES];
			[_impl->nsWindow makeKeyAndOrderFront:nil];
			MacOS::HandleWindowFocusChange(*_impl, true);
		}
	}

	bool Window::IsVisible() const {
		return _impl && _impl->visible;
	}

	bool Window::IsFocused() const {
		return _impl && _impl->focused;
	}

	bool Window::IsMinimized() const {
		return _impl && (_impl->state == WindowState::Minimized || (_impl->nsWindow && _impl->nsWindow.isMiniaturized));
	}

	bool Window::IsMaximized() const {
		return _impl && _impl->state == WindowState::Maximized;
	}

	void Window::SetTitle(std::string_view utf8) {
		if (!_impl) {
			return;
		}
		_impl->title = str(utf8);
		if (_impl->nsWindow) {
			@autoreleasepool {
				NSString* title = [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
				_impl->nsWindow.title = title ? title : @"";
			}
		}
	}

	str Window::GetTitle() const {
		return _impl ? _impl->title : str();
	}

	void Window::SetIcon(std::span<const WindowIconImage> images) {
		if (!_impl) {
			return;
		}
		@autoreleasepool {
			NSImage* image = MacOS::BuildIconImage(images);
			_impl->iconImage = image;
			if (_impl->nsWindow) {
				[_impl->nsWindow setValue:image forKey:@"shalltearIconImage"];
			}
			if (WindowSystem::GetPrimaryWindow().GetInstanceId() == GetInstanceId()) {
				[NSApp setApplicationIconImage:image];
			}
		}
	}

	WindowFlags Window::GetFlags() const {
		return _impl ? _impl->flags : WindowFlags::None;
	}

	void Window::SetCursor(SystemCursor cursor) {
		if (!_impl || _impl->cursor == cursor) {
			return;
		}
		const SystemCursor previousEffective = MacOS::EffectiveWindowCursor(*_impl);
		_impl->cursor = cursor;
		if (MacOS::EffectiveWindowCursor(*_impl) == previousEffective) {
			return;
		}
		if (_impl->nsWindow && _impl->view) {
			@autoreleasepool {
				[_impl->nsWindow invalidateCursorRectsForView:_impl->view];
				if (_impl->mouseInside) {
					MacOS::ApplyWindowCursor(*_impl);
				}
			}
		}
	}

	SystemCursor Window::GetCursor() const {
		return _impl ? _impl->cursor : SystemCursor::Arrow;
	}

	void Window::SetCursorMode(CursorMode mode) {
		if (!_impl) {
			return;
		}
		@autoreleasepool {
			MacOS::ApplyCursorMode(*_impl, mode);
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
		if (_impl) {
			handle.display = (__bridge void*)_impl->nsWindow;
			handle.window = (__bridge void*)_impl->metalLayer;
		}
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
			MacOS::PrepareApplicationForSession();
			if (NSApp) {
				@autoreleasepool {
					while (NSEvent* stale = [NSApp nextEventMatchingMask:NSEventMaskAny
															   untilDate:nil
																  inMode:NSDefaultRunLoopMode
																 dequeue:YES]) {
						// process stale AppKit activation/deactivation transitions before windows open; discard stray input
						if (stale.type == NSEventTypeAppKitDefined) {
							[NSApp sendEvent:stale];
						}
					}
				}
			}
		}

		void Terminate() {
			MacOS::ResetSavedDisplayModes();
			MacOS::TeardownApplicationSession();
			if (NSApp) {
				@autoreleasepool {
					if (NSApp.presentationOptions != NSApplicationPresentationDefault) {
						[NSApp setPresentationOptions:NSApplicationPresentationDefault];
					}
					while ([NSApp nextEventMatchingMask:NSEventMaskAny
											  untilDate:nil
												 inMode:NSDefaultRunLoopMode
												dequeue:YES]) {
					}
				}
			}
		}

		bool CreateNative(Window& window, const WindowDesc& desc) {
			if (!MacOS::IsDisplayAvailable()) {
				return false;
			}
			@autoreleasepool {
				MacOS::EnsureApplicationInitialized();

				auto* impl = New<Window::Impl>(MemTag::Platform);
				impl->self = Handle<Window>(&window);
				impl->flags = desc.flags;
				impl->title = desc.title;
				impl->minClientSize = desc.minClientSize;
				impl->maxClientSize = desc.maxClientSize;
				impl->windowedStyleMask = StyleMaskForFlags(desc.flags);
				WindowInternalAccess::GetImpl(window) = impl;

				const f32 initialScale = MacOS::PrimaryScreenScale();
				impl->scale = initialScale;
				Vec2I clientPx = desc.clientSize;
				if (HasFlag(desc.flags, WindowFlags::ScaleToMonitor)) {
					clientPx.x = static_cast<i32>(std::lround(static_cast<f32>(clientPx.x) * initialScale));
					clientPx.y = static_cast<i32>(std::lround(static_cast<f32>(clientPx.y) * initialScale));
				}
				clientPx.x = Math::Max(1, clientPx.x);
				clientPx.y = Math::Max(1, clientPx.y);

				const NSRect initialContentPt =
					NSMakeRect(0, 0, static_cast<CGFloat>(clientPx.x) / initialScale, static_cast<CGFloat>(clientPx.y) / initialScale);
				if (!MacOS::CreateNativeWindowObjects(*impl, initialContentPt, impl->windowedStyleMask)) {
					WindowInternalAccess::GetImpl(window) = nullptr;
					Delete(impl);
					return false;
				}

				if (HasFlag(desc.flags, WindowFlags::AlwaysOnTop)) {
					impl->nsWindow.level = NSFloatingWindowLevel;
				}
				if (HasFlag(desc.flags, WindowFlags::NoMaximize)) {
					if (NSButton* zoomBtn = [impl->nsWindow standardWindowButton:NSWindowZoomButton]) {
						zoomBtn.enabled = NO;
					}
				}
				if (Window* owner = desc.owner.Get()) {
					if (Window::Impl* ownerImpl = WindowInternalAccess::GetImpl(*owner)) {
						if (ownerImpl->nsWindow) {
							[ownerImpl->nsWindow addChildWindow:impl->nsWindow ordered:NSWindowAbove];
						}
					}
				}

				NSString* title = [[NSString alloc] initWithBytes:desc.title.data() length:desc.title.size() encoding:NSUTF8StringEncoding];
				impl->nsWindow.title = title ? title : @"";

				impl->scale = MacOS::WindowBackingScale(impl->nsWindow);
				MacOS::ApplySizeConstraints(*impl, false);

				Vec2I targetPos{100, 100};
				if (desc.position.has_value()) {
					targetPos = *desc.position;
				} else {
					const auto monitors = WindowSystem::GetMonitors();
					if (!monitors.empty()) {
						const RectI work = monitors[0].workArea;
						targetPos.x = work.position.x + Math::Max(0, (work.size.x - clientPx.x) / 2);
						targetPos.y = work.position.y + Math::Max(0, (work.size.y - clientPx.y) / 2);
					}
				}

				const NSRect framePt = FrameForPositionAndClient(impl->nsWindow, impl->windowedStyleMask, targetPos, clientPx, impl->scale);
				SetFrameAndSync(*impl, framePt, false);
				impl->restoredPosition = impl->position;
				impl->restoredClientSize = impl->clientSize;
				impl->constructed = true;

				if (!HasFlag(desc.flags, WindowFlags::Hidden)) {
					impl->visible = true;
					[NSApp activateIgnoringOtherApps:YES];
					[impl->nsWindow makeKeyAndOrderFront:nil];
					MacOS::HandleWindowFocusChange(*impl, true);
				}
				return true;
			}
		}

		void DestroyNative(Window& window) {
			if (auto*& impl = WindowInternalAccess::GetImpl(window)) {
				@autoreleasepool {
					impl->destroying = true;
					MacOS::SyncFullscreenNotchBackdrop(*impl);
					MacOS::SyncApplicationPresentationOptions();
					MacOS::ReleaseCursorMode(*impl);
					MacOS::DestroyNativeWindowObjects(*impl);
				}
				Delete(impl);
				impl = nullptr;
			}
		}

	} // namespace WindowBackend

} // namespace Shalltear
