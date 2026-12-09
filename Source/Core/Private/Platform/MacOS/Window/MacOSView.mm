#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include "Input/InputInternal.h"
#include "UI/UIScreenInternal.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <algorithm>
#include <cmath>

namespace {

	bool WantsTextInput(const Shalltear::Window::Impl& impl) {
		return Shalltear::UISystem::WantsKeyboard(impl.self) || Shalltear::UIScreenInternal::ScreenWantsKeyboard();
	}

} // anonymous namespace

@interface ShalltearWindow : NSWindow
@property(nonatomic, strong) NSImage* shalltearIconImage;
@end

@implementation ShalltearWindow
@synthesize shalltearIconImage;
- (BOOL)canBecomeKeyWindow {
	return YES;
}
- (BOOL)canBecomeMainWindow {
	return YES;
}
- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen*)screen {
	(void)screen;
	return frameRect;
}
@end

@interface ShalltearContentView : NSView <NSTextInputClient> {
@public
	Shalltear::Window::Impl* _impl;
	NSRange _markedRange;
	NSRange _selectedRange;
}
@end

@implementation ShalltearContentView

- (instancetype)initWithFrame:(NSRect)frameRect impl:(Shalltear::Window::Impl*)impl {
	self = [super initWithFrame:frameRect];
	if (self) {
		_impl = impl;
		_markedRange = NSMakeRange(NSNotFound, 0);
		_selectedRange = NSMakeRange(0, 0);
		self.wantsLayer = YES;
		self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
		if (Shalltear::HasFlag(impl->flags, Shalltear::WindowFlags::AcceptFileDrops)) {
			[self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
		}
	}
	return self;
}

- (CALayer*)makeBackingLayer {
	CAMetalLayer* layer = [CAMetalLayer layer];
	if (_impl) {
		_impl->metalLayer = layer;
	}
	return layer;
}

- (BOOL)wantsUpdateLayer {
	return NO;
}

- (BOOL)acceptsFirstResponder {
	return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
	(void)event;
	return YES;
}

- (void)updateTrackingAreas {
	[super updateTrackingAreas];
	if (!_impl) {
		return;
	}
	if (_impl->trackingArea) {
		[self removeTrackingArea:_impl->trackingArea];
		_impl->trackingArea = nil;
	}
	const NSTrackingAreaOptions options =
		NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
	_impl->trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:options owner:self userInfo:nil];
	[self addTrackingArea:_impl->trackingArea];
}

- (void)resetCursorRects {
	if (!_impl || _impl->cursorMode == Shalltear::CursorMode::Hidden || _impl->cursorMode == Shalltear::CursorMode::Locked) {
		return;
	}
	[self addCursorRect:self.bounds cursor:Shalltear::MacOS::CursorForSystem(_impl->cursor)];
}

- (void)mouseEntered:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	_impl->mouseInside = true;
	Shalltear::MacOS::ApplyWindowCursor(*_impl);
	Shalltear::InputEvent ev;
	ev.type = Shalltear::InputEventType::MouseEnter;
	ev.window = _impl->self;
	ev.mods = mods;
	ev.mousePosPx = pt;
	Shalltear::InputInternal::PushEvent(ev);
}

- (void)mouseExited:(NSEvent*)event {
	if (!_impl || !_impl->mouseInside) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	_impl->mouseInside = false;
	Shalltear::InputEvent ev;
	ev.type = Shalltear::InputEventType::MouseLeave;
	ev.window = _impl->self;
	ev.mods = mods;
	ev.mousePosPx = pt;
	Shalltear::InputInternal::PushEvent(ev);
}

- (void)handlePointerMove:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	const Shalltear::f32 scale = _impl->scale > 0.0f ? _impl->scale : 1.0f;
	const Shalltear::Vec2 delta{static_cast<Shalltear::f32>(event.deltaX) * scale,
								static_cast<Shalltear::f32>(event.deltaY) * scale};
	Shalltear::MacOS::DispatchMouseMove(*_impl, pt, delta, Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)mouseMoved:(NSEvent*)event {
	[self handlePointerMove:event];
}
- (void)mouseDragged:(NSEvent*)event {
	[self handlePointerMove:event];
}
- (void)rightMouseDragged:(NSEvent*)event {
	[self handlePointerMove:event];
}
- (void)otherMouseDragged:(NSEvent*)event {
	[self handlePointerMove:event];
}

- (void)mouseDown:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	if (Shalltear::HasFlag(_impl->flags, Shalltear::WindowFlags::Borderless) && _impl->hitTest) {
		if (Shalltear::Window* win = _impl->self.Get()) {
			const Shalltear::HitTestResult hit = _impl->hitTest(*win, pt, _impl->hitTestUser);
			if (hit == Shalltear::HitTestResult::Caption) {
				[_impl->nsWindow performWindowDragWithEvent:event];
				return;
			}
			if (hit == Shalltear::HitTestResult::CloseButton) {
				Shalltear::MacOS::DispatchCloseRequest(*_impl);
				return;
			}
			if (hit == Shalltear::HitTestResult::MinimizeButton) {
				win->Minimize();
				return;
			}
			if (hit == Shalltear::HitTestResult::MaximizeButton) {
				if (win->IsMaximized()) {
					win->Restore();
				} else {
					win->Maximize();
				}
				return;
			}
		}
	}
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MouseButton::Left, true, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)mouseUp:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MouseButton::Left, false, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)rightMouseDown:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MouseButton::Right, true, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)rightMouseUp:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MouseButton::Right, false, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)otherMouseDown:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MacOS::MouseButtonFromNumber(event.buttonNumber), true, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)otherMouseUp:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::MacOS::DispatchMouseButton(*_impl, Shalltear::MacOS::MouseButtonFromNumber(event.buttonNumber), false, pt,
										  Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (void)scrollWheel:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
	Shalltear::f32 dx = static_cast<Shalltear::f32>(event.scrollingDeltaX);
	Shalltear::f32 dy = static_cast<Shalltear::f32>(event.scrollingDeltaY);
	if (event.hasPreciseScrollingDeltas) {
		dx *= 0.1f;
		dy *= 0.1f;
	}
	Shalltear::MacOS::DispatchMouseWheel(*_impl, {-dx, dy}, pt, Shalltear::MacOS::ModsFromFlags(event.modifierFlags));
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
	if (!_impl || !event || event.type != NSEventTypeKeyDown) {
		return NO;
	}
	if ((event.modifierFlags & NSEventModifierFlagCommand) == 0) {
		return NO;
	}
	const Shalltear::Key key = Shalltear::MacOS::KeyFromMacKeyCode(event.keyCode);
	if (key == Shalltear::Key::Unknown) {
		return NO;
	}
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	// let Cmd+Q reach the app menu so quit triggers applicationShouldTerminate:
	if (key == Shalltear::Key::Q && mods == Shalltear::KeyMod::Super) {
		return NO;
	}
	if (!Shalltear::MacOS::IsModifierKey(key) &&
		std::find(_impl->commandHeldKeys.begin(), _impl->commandHeldKeys.end(), key) == _impl->commandHeldKeys.end()) {
		_impl->commandHeldKeys.push_back(key);
	}
	Shalltear::MacOS::DispatchKey(*_impl, key, Shalltear::MacOS::ScancodeFromKey(key), true, event.isARepeat == YES, mods);
	return YES;
}

- (void)keyDown:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Key key = Shalltear::MacOS::KeyFromMacKeyCode(event.keyCode);
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	Shalltear::MacOS::DispatchKey(*_impl, key, Shalltear::MacOS::ScancodeFromKey(key), true, event.isARepeat == YES, mods);
	const bool ctrlChord = Shalltear::HasFlag(mods, Shalltear::KeyMod::Ctrl) && !Shalltear::HasFlag(mods, Shalltear::KeyMod::Alt);
	if (!ctrlChord && !Shalltear::HasFlag(mods, Shalltear::KeyMod::Super)) {
		if (WantsTextInput(*_impl)) {
			[self interpretKeyEvents:@[ event ]];
		} else {
			if (_markedRange.location != NSNotFound) {
				[[self inputContext] discardMarkedText];
				_markedRange = NSMakeRange(NSNotFound, 0);
			}
			Shalltear::MacOS::DispatchTextString(*_impl, event.characters, mods);
		}
	}
}

- (void)keyUp:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Key key = Shalltear::MacOS::KeyFromMacKeyCode(event.keyCode);
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	auto& held = _impl->commandHeldKeys;
	held.erase(std::remove(held.begin(), held.end(), key), held.end());
	Shalltear::MacOS::DispatchKey(*_impl, key, Shalltear::MacOS::ScancodeFromKey(key), false, false, mods);
}

- (void)flagsChanged:(NSEvent*)event {
	if (!_impl) {
		return;
	}
	const Shalltear::Key key = Shalltear::MacOS::KeyFromMacKeyCode(event.keyCode);
	if (key == Shalltear::Key::Unknown) {
		return;
	}
	const bool down = Shalltear::MacOS::ModifierDownFromDeviceMask(key, event.modifierFlags);
	const Shalltear::KeyMod mods = Shalltear::MacOS::ModsFromFlags(event.modifierFlags);
	// AppKit omits keyUp: for non-modifier keys pressed while Command is held
	if ((event.modifierFlags & NSEventModifierFlagCommand) == 0 && !_impl->commandHeldKeys.empty()) {
		Shalltear::Vector<Shalltear::Key> releaseKeys{Shalltear::GetMemoryResource(Shalltear::MemTag::Platform)};
		releaseKeys.swap(_impl->commandHeldKeys);
		for (Shalltear::Key heldKey : releaseKeys) {
			Shalltear::MacOS::DispatchKey(*_impl, heldKey, Shalltear::MacOS::ScancodeFromKey(heldKey), false, false, mods);
		}
	}
	Shalltear::MacOS::DispatchKey(*_impl, key, Shalltear::MacOS::ScancodeFromKey(key), down, false, mods);
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
	(void)replacementRange;
	if (!_impl) {
		return;
	}
	NSString* strObj = [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString*)string string] : (NSString*)string;
	const NSEvent* current = [NSApp currentEvent];
	const Shalltear::KeyMod mods = current ? Shalltear::MacOS::ModsFromFlags(current.modifierFlags) : Shalltear::InputInternal::CurrentMods();
	Shalltear::MacOS::DispatchTextString(*_impl, strObj, mods);
	_markedRange = NSMakeRange(NSNotFound, 0);
}

- (void)doCommandBySelector:(SEL)selector {
	(void)selector;
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange {
	(void)replacementRange;
	NSString* strObj = [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString*)string string] : (NSString*)string;
	_markedRange = strObj.length > 0 ? NSMakeRange(0, strObj.length) : NSMakeRange(NSNotFound, 0);
	_selectedRange = selectedRange;
}

- (void)unmarkText {
	_markedRange = NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange {
	return _selectedRange;
}

- (NSRange)markedRange {
	return _markedRange;
}

- (BOOL)hasMarkedText {
	return _markedRange.location != NSNotFound;
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
	(void)range;
	(void)actualRange;
	return nil;
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText {
	return @[];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
	(void)range;
	(void)actualRange;
	if (!_impl || !_impl->nsWindow) {
		return NSZeroRect;
	}
	return [_impl->nsWindow convertRectToScreen:NSMakeRect(0, 0, 1, 1)];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
	(void)point;
	return 0;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
	(void)sender;
	return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
	if (!_impl || !Shalltear::MacOS::CanPublish(*_impl)) {
		return NO;
	}
	NSPasteboard* pb = [sender draggingPasteboard];
	NSArray<NSURL*>* urls = [pb readObjectsForClasses:@[ [NSURL class] ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
	if (!urls || urls.count == 0) {
		return NO;
	}
	std::vector<Shalltear::str> paths;
	paths.reserve(urls.count);
	for (NSURL* url in urls) {
		if (url.fileURL && url.path) {
			paths.emplace_back(url.path.UTF8String);
		}
	}
	if (paths.empty()) {
		return NO;
	}
	const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, [sender draggingLocation]);
	Shalltear::WindowEvents::FilesDropped.Publish(Shalltear::EventBus::GetGlobal(),
												  Shalltear::FilesDroppedEvent{_impl->self, pt, std::move(paths)});
	return YES;
}

@end

@interface ShalltearWindowDelegate : NSObject <NSWindowDelegate> {
@public
	Shalltear::Window::Impl* _impl;
}
@end

@implementation ShalltearWindowDelegate

- (instancetype)initWithImpl:(Shalltear::Window::Impl*)impl {
	self = [super init];
	if (self) {
		_impl = impl;
	}
	return self;
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
	(void)sender;
	if (_impl) {
		Shalltear::MacOS::DispatchCloseRequest(*_impl);
	}
	return NO;
}

- (void)windowWillStartLiveResize:(NSNotification*)notification {
	(void)notification;
	if (!_impl) {
		return;
	}
	_impl->inLiveResize = true;
	_impl->liveResizeTimer = [NSTimer timerWithTimeInterval:1.0 / 60.0
													repeats:YES
													  block:^(NSTimer*) {
														Shalltear::WindowInternal::InvokeModalTick();
													  }];
	[[NSRunLoop mainRunLoop] addTimer:_impl->liveResizeTimer forMode:NSEventTrackingRunLoopMode];
}

- (void)windowDidEndLiveResize:(NSNotification*)notification {
	(void)notification;
	if (!_impl) {
		return;
	}
	_impl->inLiveResize = false;
	if (_impl->liveResizeTimer) {
		[_impl->liveResizeTimer invalidate];
		_impl->liveResizeTimer = nil;
	}
	Shalltear::MacOS::SyncWindowGeometry(*_impl, false);
}

- (void)windowDidResize:(NSNotification*)notification {
	(void)notification;
	if (_impl) {
		Shalltear::MacOS::SyncWindowGeometry(*_impl, _impl->inLiveResize);
	}
}

- (void)windowDidMove:(NSNotification*)notification {
	(void)notification;
	if (_impl) {
		Shalltear::MacOS::SyncWindowPosition(*_impl);
	}
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
	(void)notification;
	if (_impl) {
		Shalltear::MacOS::SyncBackingScale(*_impl);
	}
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
	(void)notification;
	if (_impl) {
		Shalltear::MacOS::HandleWindowFocusChange(*_impl, true);
	}
}

- (void)windowDidResignKey:(NSNotification*)notification {
	(void)notification;
	if (!_impl) {
		return;
	}
	// if another Shalltear window is already key, skip full deactivation so held keys transfer cleanly
	NSWindow* keyWin = [NSApp keyWindow];
	if (keyWin && keyWin != _impl->nsWindow) {
		if (Shalltear::Window::Impl* other = Shalltear::MacOS::ResolveWindowByNumber(keyWin.windowNumber)) {
			(void)other;
			_impl->focused = false;
			if (Shalltear::MacOS::CanPublish(*_impl)) {
				Shalltear::WindowEvents::Focus.Publish(Shalltear::EventBus::GetGlobal(),
													   Shalltear::WindowFocusEvent{_impl->self, false});
			}
			return;
		}
	}
	Shalltear::MacOS::HandleWindowFocusChange(*_impl, false);
}

- (void)windowDidMiniaturize:(NSNotification*)notification {
	(void)notification;
	if (!_impl || _impl->destroying) {
		return;
	}
	if (_impl->state != Shalltear::WindowState::Minimized) {
		_impl->state = Shalltear::WindowState::Minimized;
		if (Shalltear::MacOS::CanPublish(*_impl)) {
			Shalltear::WindowEvents::StateChanged.Publish(Shalltear::EventBus::GetGlobal(),
														  Shalltear::WindowStateEvent{_impl->self, Shalltear::WindowState::Minimized});
		}
	}
}

- (void)windowDidDeminiaturize:(NSNotification*)notification {
	(void)notification;
	if (!_impl || _impl->destroying) {
		return;
	}
	if (_impl->state == Shalltear::WindowState::Minimized) {
		const Shalltear::WindowState restored = _impl->preMinimizeState != Shalltear::WindowState::Minimized
													? _impl->preMinimizeState
													: Shalltear::WindowState::Normal;
		_impl->state = restored;
		if (Shalltear::MacOS::CanPublish(*_impl)) {
			Shalltear::WindowEvents::StateChanged.Publish(Shalltear::EventBus::GetGlobal(),
														  Shalltear::WindowStateEvent{_impl->self, restored});
		}
	}
}

@end

namespace Shalltear::MacOS {

	bool CreateNativeWindowObjects(Window::Impl& impl, NSRect contentRectPt, NSWindowStyleMask styleMask) {
		ShalltearWindow* nsWindow = [[ShalltearWindow alloc] initWithContentRect:contentRectPt
																	   styleMask:styleMask
																		 backing:NSBackingStoreBuffered
																		   defer:NO];
		if (!nsWindow) {
			return false;
		}
		nsWindow.releasedWhenClosed = NO;
		nsWindow.acceptsMouseMovedEvents = YES;
		nsWindow.restorable = NO;

		ShalltearContentView* view = [[ShalltearContentView alloc] initWithFrame:NSMakeRect(0, 0, contentRectPt.size.width,
																							contentRectPt.size.height)
																			impl:&impl];
		if (!view) {
			[nsWindow close];
			return false;
		}
		// access .layer to trigger makeBackingLayer and populate impl.metalLayer
		CALayer* backingLayer = view.layer;
		if (!impl.metalLayer && [backingLayer isKindOfClass:[CAMetalLayer class]]) {
			impl.metalLayer = static_cast<CAMetalLayer*>(backingLayer);
		}
		nsWindow.contentView = view;
		[nsWindow makeFirstResponder:view];

		ShalltearWindowDelegate* delegate = [[ShalltearWindowDelegate alloc] initWithImpl:&impl];
		nsWindow.delegate = delegate;

		impl.nsWindow = nsWindow;
		impl.view = view;
		impl.delegate = delegate;
		return true;
	}

	void DestroyNativeWindowObjects(Window::Impl& impl) {
		if (impl.liveResizeTimer) {
			[impl.liveResizeTimer invalidate];
			impl.liveResizeTimer = nil;
		}
		if ([impl.view isKindOfClass:[ShalltearContentView class]]) {
			if (impl.trackingArea) {
				[impl.view removeTrackingArea:impl.trackingArea];
				impl.trackingArea = nil;
			}
			static_cast<ShalltearContentView*>(impl.view)->_impl = nullptr;
		}
		if ([impl.delegate isKindOfClass:[ShalltearWindowDelegate class]]) {
			static_cast<ShalltearWindowDelegate*>(impl.delegate)->_impl = nullptr;
		}
		if (impl.nsWindow) {
			impl.nsWindow.delegate = nil;
			[impl.nsWindow orderOut:nil];
			[impl.nsWindow close];
			impl.nsWindow = nil;
		}
		impl.metalLayer = nil;
		impl.view = nil;
		impl.delegate = nil;
		impl.iconImage = nil;
	}

} // namespace Shalltear::MacOS
