#pragma once

#include "Window/WindowInternal.h"

#include "Shalltear/Core/Input/InputCodes.h"

#ifdef __OBJC__
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#endif

namespace Shalltear::MacOS {

	Key KeyFromMacKeyCode(u16 keyCode);
	u16 MacKeyCodeFromKey(Key key);
	u16 ScancodeFromKey(Key key);
	KeyMod ModsFromFlags(u64 modifierFlags);
	bool IsModifierKey(Key key);

#ifdef __OBJC__
	enum class SyntheticEventSubtype : short {
		Wake = 0x5301,
		Close = 0x5302,
		Focus = 0x5303,
		FocusMove = 0x5304,
		Key = 0x5305,
		Text = 0x5306,
		MouseMove = 0x5307,
		MouseButton = 0x5308,
		MouseWheel = 0x5309,
		WaitTimeout = 0x530A,
	};

	void EnsureApplicationInitialized();
	void PrepareApplicationForSession();
	void TeardownApplicationSession();
	bool IsDisplayAvailable();
	bool CanPublish(const Window::Impl& impl);
	Vec2I ClientPxFromEventPoint(Window::Impl& impl, NSPoint windowPt);
	Window::Impl* ResolveWindowByNumber(NSInteger windowNumber);
	bool ModifierDownFromDeviceMask(Key key, u64 flags);
	MouseButton MouseButtonFromNumber(NSInteger buttonNumber);
	f32 PrimaryScreenHeightPt();
	f32 PrimaryScreenScale();
	f32 WindowBackingScale(NSWindow* nsWindow);
	NSPoint TopLeftPxToCocoaOrigin(Vec2I topLeftPx, Vec2I outerSizePx, f32 scale);
	Vec2I CocoaOriginToTopLeftPx(NSRect framePt, f32 scale);
	NSRect TopLeftRectPxToCocoa(RectI rectPx, f32 scale);
	RectI CocoaRectToTopLeftPx(NSRect rectPt, f32 scale);
	MonitorInfo MonitorInfoFromScreen(NSScreen* screen, bool isPrimary);
	void ApplyWindowCursor(Window::Impl& impl);
	SystemCursor EffectiveWindowCursor(const Window::Impl& impl);
	void ApplySizeConstraints(Window::Impl& impl, bool fullscreen);
	void SyncApplicationPresentationOptions();
	void SyncFullscreenNotchBackdrop(Window::Impl& impl);
	void ApplyCursorMode(Window::Impl& impl, CursorMode mode);
	void ReleaseCursorMode(Window::Impl& impl);
	void HandleWindowFocusChange(Window::Impl& impl, bool gained);
	void DispatchCodepoint(Window::Impl& impl, char32_t codepoint, KeyMod mods);
	void DispatchTextString(Window::Impl& impl, NSString* text, KeyMod mods);
	void DispatchKey(Window::Impl& impl, Key key, u16 scancode, bool down, bool repeat, KeyMod mods);
	void DispatchMouseMove(Window::Impl& impl, Vec2I clientPx, Vec2 deltaPx, KeyMod mods);
	void DispatchMouseButton(Window::Impl& impl, MouseButton button, bool down, Vec2I clientPx, KeyMod mods);
	void DispatchMouseWheel(Window::Impl& impl, Vec2 notches, Vec2I clientPx, KeyMod mods);
	void DispatchCloseRequest(Window::Impl& impl);
	void SyncWindowGeometry(Window::Impl& impl, bool liveResize);
	void SyncWindowPosition(Window::Impl& impl);
	void SyncBackingScale(Window::Impl& impl);
	NSCursor* CursorForSystem(SystemCursor cursor);
	NSImage* BuildIconImage(std::span<const WindowIconImage> images);
	void ResetSavedDisplayModes();
	bool CreateNativeWindowObjects(Window::Impl& impl, NSRect contentRectPt, NSWindowStyleMask styleMask);
	void DestroyNativeWindowObjects(Window::Impl& impl);
#endif

} // namespace Shalltear::MacOS

#ifdef __OBJC__
namespace Shalltear {

	struct Window::Impl {
		Handle<Window> self;
		NSWindow* nsWindow = nil;
		NSWindow* notchBackdropWindow = nil;
		NSView* view = nil;
		CAMetalLayer* metalLayer = nil;
		id<NSWindowDelegate> delegate = nil;
		NSTrackingArea* trackingArea = nil;
		NSTimer* liveResizeTimer = nil;
		NSImage* iconImage = nil;

		str title = "Shalltear";
		Vec2I position = {0, 0};
		Vec2I clientSize = {1280, 720};
		Vec2I minClientSize = {160, 90};
		Vec2I maxClientSize = {0, 0};
		Vec2I restoredPosition = {0, 0};
		Vec2I restoredClientSize = {1280, 720};
		Vec2I renderSizeOverride = {0, 0};
		f32 scale = 1.0f;

		WindowFlags flags = WindowFlags::None;
		WindowState state = WindowState::Normal;
		WindowState preFullscreenState = WindowState::Normal;
		WindowState preMinimizeState = WindowState::Normal;
		SystemCursor cursor = SystemCursor::Arrow;
		SystemCursor edgeCursor = SystemCursor::Count;
		CursorMode cursorMode = CursorMode::Normal;
		NSWindowStyleMask windowedStyleMask = 0;

		Window::HitTestFn hitTest = nullptr;
		void* hitTestUser = nullptr;
		HitTestResult resizeEdge = HitTestResult::Client;
		NSPoint resizeStartMousePt = NSZeroPoint;
		NSRect resizeStartFramePt = NSZeroRect;

		char16_t pendingHighSurrogate = 0;
		Vector<Key> commandHeldKeys{GetMemoryResource(MemTag::Platform)};
		bool constructed = false;
		bool destroying = false;
		bool visible = false;
		bool focused = false;
		bool vsyncHint = true;
		bool mouseInside = false;
		bool inLiveResize = false;
		bool cursorHiddenByMode = false;
		bool mouseDisassociated = false;
		bool suppressMoveResize = false;
	};

} // namespace Shalltear
#endif
