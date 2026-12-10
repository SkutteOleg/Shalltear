#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include "Input/InputInternal.h"
#include "UI/UIScreenInternal.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <algorithm>
#include <cmath>

namespace {

	constexpr Shalltear::i32 RESIZE_BORDER_DIP = 8;

	bool WantsTextInput(const Shalltear::Window::Impl& impl) {
		return Shalltear::UISystem::WantsKeyboard(impl.self) || Shalltear::UIScreenInternal::ScreenWantsKeyboard();
	}

	bool IsResizeEdge(Shalltear::HitTestResult hit) {
		return hit >= Shalltear::HitTestResult::Left && hit <= Shalltear::HitTestResult::BottomRight;
	}

	Shalltear::SystemCursor EdgeCursorForHit(Shalltear::HitTestResult hit) {
		switch (hit) {
		case Shalltear::HitTestResult::Left:
		case Shalltear::HitTestResult::Right:
			return Shalltear::SystemCursor::ResizeEW;
		case Shalltear::HitTestResult::Top:
		case Shalltear::HitTestResult::Bottom:
			return Shalltear::SystemCursor::ResizeNS;
		case Shalltear::HitTestResult::TopLeft:
		case Shalltear::HitTestResult::BottomRight:
			return Shalltear::SystemCursor::ResizeNWSE;
		case Shalltear::HitTestResult::TopRight:
		case Shalltear::HitTestResult::BottomLeft:
			return Shalltear::SystemCursor::ResizeNESW;
		default:
			return Shalltear::SystemCursor::Count;
		}
	}

	Shalltear::HitTestResult ResolveBorderlessHit(const Shalltear::Window::Impl& impl, Shalltear::Vec2I clientPx) {
		if (!Shalltear::HasFlag(impl.flags, Shalltear::WindowFlags::Borderless)) {
			return Shalltear::HitTestResult::Client;
		}
		Shalltear::HitTestResult hit = Shalltear::HitTestResult::Client;
		if (Shalltear::HasFlag(impl.flags, Shalltear::WindowFlags::Resizable) &&
			impl.state == Shalltear::WindowState::Normal && impl.clientSize.x > 0 && impl.clientSize.y > 0) {
			const Shalltear::f32 scale = impl.scale > 0.0f ? impl.scale : 1.0f;
			const Shalltear::i32 frame = std::max(1, static_cast<Shalltear::i32>(std::lround(static_cast<Shalltear::f32>(RESIZE_BORDER_DIP) * scale)));
			const bool left = clientPx.x >= 0 && clientPx.x < frame;
			const bool right = clientPx.x < impl.clientSize.x && clientPx.x >= impl.clientSize.x - frame;
			const bool top = clientPx.y >= 0 && clientPx.y < frame;
			const bool bottom = clientPx.y < impl.clientSize.y && clientPx.y >= impl.clientSize.y - frame;
			hit = top && left		? Shalltear::HitTestResult::TopLeft
				  : top && right	? Shalltear::HitTestResult::TopRight
				  : bottom && left	? Shalltear::HitTestResult::BottomLeft
				  : bottom && right ? Shalltear::HitTestResult::BottomRight
				  : left			? Shalltear::HitTestResult::Left
				  : right			? Shalltear::HitTestResult::Right
				  : top				? Shalltear::HitTestResult::Top
				  : bottom			? Shalltear::HitTestResult::Bottom
									: Shalltear::HitTestResult::Client;
		}
		const bool edgeOverContent = IsResizeEdge(hit);
		if ((hit == Shalltear::HitTestResult::Client || edgeOverContent) && impl.hitTest) {
			if (Shalltear::Window* win = impl.self.Get()) {
				const Shalltear::HitTestResult result = impl.hitTest(*win, clientPx, impl.hitTestUser);
				if (result == Shalltear::HitTestResult::Content) {
					return Shalltear::HitTestResult::Client;
				}
				if (edgeOverContent) {
					return hit;
				}
				return result;
			}
		}
		return hit;
	}

	void UpdateEdgeCursor(Shalltear::Window::Impl& impl, Shalltear::SystemCursor nextEdgeCursor) {
		const Shalltear::SystemCursor previousEffective = Shalltear::MacOS::EffectiveWindowCursor(impl);
		impl.edgeCursor = nextEdgeCursor;
		if (Shalltear::MacOS::EffectiveWindowCursor(impl) == previousEffective) {
			return;
		}
		if (impl.nsWindow && impl.view) {
			[impl.nsWindow invalidateCursorRectsForView:impl.view];
			if (impl.mouseInside || impl.resizeEdge != Shalltear::HitTestResult::Client) {
				Shalltear::MacOS::ApplyWindowCursor(impl);
			}
		}
	}

	NSPoint ScreenPointForResizeEvent(const Shalltear::Window::Impl& impl, NSEvent* event) {
		if (event && event.timestamp > 0.0) {
			return [NSEvent mouseLocation];
		}
		if (impl.nsWindow && event) {
			return [impl.nsWindow convertPointToScreen:event.locationInWindow];
		}
		return [NSEvent mouseLocation];
	}

	NSRect ComputeResizedFrame(const Shalltear::Window::Impl& impl, NSPoint currentMousePt) {
		NSRect frame = impl.resizeStartFramePt;
		const CGFloat dx = currentMousePt.x - impl.resizeStartMousePt.x;
		const CGFloat dy = currentMousePt.y - impl.resizeStartMousePt.y;

		const NSSize minSize = impl.nsWindow ? impl.nsWindow.contentMinSize : NSMakeSize(1.0, 1.0);
		const NSSize maxSize = impl.nsWindow ? impl.nsWindow.contentMaxSize : NSMakeSize(FLT_MAX, FLT_MAX);
		const CGFloat minW = std::max<CGFloat>(1.0, minSize.width);
		const CGFloat minH = std::max<CGFloat>(1.0, minSize.height);
		const CGFloat maxW = maxSize.width >= minW ? maxSize.width : static_cast<CGFloat>(FLT_MAX);
		const CGFloat maxH = maxSize.height >= minH ? maxSize.height : static_cast<CGFloat>(FLT_MAX);

		const Shalltear::HitTestResult edge = impl.resizeEdge;
		const bool resizeLeft = edge == Shalltear::HitTestResult::Left ||
								edge == Shalltear::HitTestResult::TopLeft ||
								edge == Shalltear::HitTestResult::BottomLeft;
		const bool resizeRight = edge == Shalltear::HitTestResult::Right ||
								 edge == Shalltear::HitTestResult::TopRight ||
								 edge == Shalltear::HitTestResult::BottomRight;
		const bool resizeTop = edge == Shalltear::HitTestResult::Top ||
							   edge == Shalltear::HitTestResult::TopLeft ||
							   edge == Shalltear::HitTestResult::TopRight;
		const bool resizeBottom = edge == Shalltear::HitTestResult::Bottom ||
								  edge == Shalltear::HitTestResult::BottomLeft ||
								  edge == Shalltear::HitTestResult::BottomRight;

		if (resizeRight) {
			frame.size.width = std::clamp(impl.resizeStartFramePt.size.width + dx, minW, maxW);
		} else if (resizeLeft) {
			const CGFloat newW = std::clamp(impl.resizeStartFramePt.size.width - dx, minW, maxW);
			frame.origin.x = impl.resizeStartFramePt.origin.x + (impl.resizeStartFramePt.size.width - newW);
			frame.size.width = newW;
		}
		// Cocoa +Y is up: dragging top up grows height, dragging bottom down lowers origin.y and grows height
		if (resizeTop) {
			frame.size.height = std::clamp(impl.resizeStartFramePt.size.height + dy, minH, maxH);
		} else if (resizeBottom) {
			const CGFloat newH = std::clamp(impl.resizeStartFramePt.size.height - dy, minH, maxH);
			frame.origin.y = impl.resizeStartFramePt.origin.y + (impl.resizeStartFramePt.size.height - newH);
			frame.size.height = newH;
		}
		return frame;
	}

	void EndBorderlessResize(Shalltear::Window::Impl& impl) {
		if (impl.resizeEdge == Shalltear::HitTestResult::Client) {
			return;
		}
		impl.resizeEdge = Shalltear::HitTestResult::Client;
		impl.inLiveResize = false;
		Shalltear::MacOS::SyncWindowGeometry(impl, false);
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

@interface ShalltearNotchBackdropWindow : NSWindow
@end

@implementation ShalltearNotchBackdropWindow
- (BOOL)canBecomeKeyWindow {
	return NO;
}
- (BOOL)canBecomeMainWindow {
	return NO;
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
		NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect;
	_impl->trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:options owner:self userInfo:nil];
	[self addTrackingArea:_impl->trackingArea];
}

- (void)resetCursorRects {
	if (!_impl || _impl->cursorMode == Shalltear::CursorMode::Hidden || _impl->cursorMode == Shalltear::CursorMode::Locked) {
		return;
	}
	[self addCursorRect:self.bounds cursor:Shalltear::MacOS::CursorForSystem(Shalltear::MacOS::EffectiveWindowCursor(*_impl))];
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
	if (_impl->resizeEdge == Shalltear::HitTestResult::Client) {
		UpdateEdgeCursor(*_impl, Shalltear::SystemCursor::Count);
	}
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
	if (_impl && _impl->resizeEdge == Shalltear::HitTestResult::Client &&
		Shalltear::HasFlag(_impl->flags, Shalltear::WindowFlags::Borderless)) {
		const Shalltear::Vec2I pt = Shalltear::MacOS::ClientPxFromEventPoint(*_impl, event.locationInWindow);
		UpdateEdgeCursor(*_impl, EdgeCursorForHit(ResolveBorderlessHit(*_impl, pt)));
	}
	[self handlePointerMove:event];
}
- (void)mouseDragged:(NSEvent*)event {
	if (_impl && _impl->resizeEdge != Shalltear::HitTestResult::Client && _impl->nsWindow) {
		const NSPoint currentMousePt = ScreenPointForResizeEvent(*_impl, event);
		const NSRect frame = ComputeResizedFrame(*_impl, currentMousePt);
		[_impl->nsWindow setFrame:frame display:_impl->visible ? YES : NO];
		Shalltear::MacOS::SyncWindowGeometry(*_impl, true);
		Shalltear::MacOS::SyncWindowPosition(*_impl);
		return;
	}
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
	if (Shalltear::HasFlag(_impl->flags, Shalltear::WindowFlags::Borderless)) {
		const Shalltear::HitTestResult hit = ResolveBorderlessHit(*_impl, pt);
		if (IsResizeEdge(hit) && _impl->nsWindow) {
			_impl->resizeEdge = hit;
			_impl->resizeStartMousePt = ScreenPointForResizeEvent(*_impl, event);
			_impl->resizeStartFramePt = _impl->nsWindow.frame;
			_impl->inLiveResize = true;
			UpdateEdgeCursor(*_impl, EdgeCursorForHit(hit));
			return;
		}
		if (Shalltear::Window* win = _impl->self.Get()) {
			if (hit == Shalltear::HitTestResult::Caption) {
				if (event.clickCount == 2 &&
					Shalltear::HasFlag(_impl->flags, Shalltear::WindowFlags::Resizable) &&
					!Shalltear::HasFlag(_impl->flags, Shalltear::WindowFlags::NoMaximize)) {
					if (win->IsMaximized()) {
						win->Restore();
					} else {
						win->Maximize();
					}
					return;
				}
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
	if (_impl->resizeEdge != Shalltear::HitTestResult::Client) {
		EndBorderlessResize(*_impl);
		UpdateEdgeCursor(*_impl, EdgeCursorForHit(ResolveBorderlessHit(*_impl, pt)));
		return;
	}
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
		Shalltear::MacOS::SyncFullscreenNotchBackdrop(*_impl);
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
	EndBorderlessResize(*_impl);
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
		Shalltear::MacOS::SyncFullscreenNotchBackdrop(*_impl);
		Shalltear::MacOS::SyncApplicationPresentationOptions();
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
		Shalltear::MacOS::SyncFullscreenNotchBackdrop(*_impl);
		Shalltear::MacOS::SyncApplicationPresentationOptions();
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

	void SyncFullscreenNotchBackdrop(Window::Impl& impl) {
		auto clearBackdrop = [&impl]() {
			if (!impl.notchBackdropWindow) {
				return;
			}
			if (impl.nsWindow) {
				[impl.nsWindow removeChildWindow:impl.notchBackdropWindow];
			}
			[impl.notchBackdropWindow orderOut:nil];
			[impl.notchBackdropWindow close];
			impl.notchBackdropWindow = nil;
		};

		if (!impl.nsWindow || impl.destroying || !impl.visible || impl.state != WindowState::Fullscreen) {
			clearBackdrop();
			return;
		}
		NSScreen* screen = impl.nsWindow.screen ? impl.nsWindow.screen : [NSScreen screens].firstObject;
		if (!screen) {
			clearBackdrop();
			return;
		}
		const NSRect screenFrame = screen.frame;
		const NSRect windowFrame = impl.nsWindow.frame;
		const CGFloat stripBottom = NSMaxY(windowFrame);
		const CGFloat stripHeight = NSMaxY(screenFrame) - stripBottom;
		if (stripHeight < 1.0) {
			clearBackdrop();
			return;
		}
		const NSRect stripFrame = NSMakeRect(screenFrame.origin.x, stripBottom, screenFrame.size.width, stripHeight);
		if (!impl.notchBackdropWindow) {
			ShalltearNotchBackdropWindow* backdrop = [[ShalltearNotchBackdropWindow alloc]
				initWithContentRect:stripFrame
						  styleMask:NSWindowStyleMaskBorderless
							backing:NSBackingStoreBuffered
							  defer:NO];
			if (!backdrop) {
				return;
			}
			backdrop.releasedWhenClosed = NO;
			backdrop.backgroundColor = [NSColor blackColor];
			backdrop.opaque = YES;
			backdrop.hasShadow = NO;
			backdrop.ignoresMouseEvents = YES;
			backdrop.restorable = NO;
			backdrop.level = impl.nsWindow.level;
			impl.notchBackdropWindow = backdrop;
			[impl.nsWindow addChildWindow:backdrop ordered:NSWindowBelow];
		}
		[impl.notchBackdropWindow setFrame:stripFrame display:YES];
		[impl.notchBackdropWindow orderWindow:NSWindowBelow relativeTo:impl.nsWindow.windowNumber];
	}

	void DestroyNativeWindowObjects(Window::Impl& impl) {
		SyncFullscreenNotchBackdrop(impl);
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
