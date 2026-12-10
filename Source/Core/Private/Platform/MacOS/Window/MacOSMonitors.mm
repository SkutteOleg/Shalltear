#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"

#import <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace Shalltear::MacOS {

	namespace {

		std::unordered_map<u64, CGDisplayModeRef>& SavedDisplayModes() {
			static std::unordered_map<u64, CGDisplayModeRef> modes;
			return modes;
		}

		CGDirectDisplayID DisplayIdOfScreen(NSScreen* screen) {
			if (!screen) {
				return kCGNullDirectDisplay;
			}
			NSDictionary<NSDeviceDescriptionKey, id>* desc = screen.deviceDescription;
			NSNumber* screenNumber = desc[@"NSScreenNumber"];
			return screenNumber ? static_cast<CGDirectDisplayID>(screenNumber.unsignedIntValue) : kCGNullDirectDisplay;
		}

		f32 ScreenMaxFramesPerSecond(NSScreen* screen) {
			if (!screen) {
				return 0.0f;
			}
			if (@available(macOS 12.0, *)) {
				const NSInteger maxFps = screen.maximumFramesPerSecond;
				if (maxFps > 1) {
					return static_cast<f32>(maxFps);
				}
			}
			return 0.0f;
		}

		f32 ScreenMaxFramesPerSecond(CGDirectDisplayID displayId) {
			if (displayId == kCGNullDirectDisplay) {
				return 0.0f;
			}
			for (NSScreen* screen in [NSScreen screens]) {
				if (DisplayIdOfScreen(screen) == displayId) {
					return ScreenMaxFramesPerSecond(screen);
				}
			}
			return 0.0f;
		}

		f32 DisplayRefreshRate(CGDirectDisplayID displayId, NSScreen* screen) {
			if (displayId != kCGNullDirectDisplay) {
				if (CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displayId)) {
					const f64 rate = CGDisplayModeGetRefreshRate(mode);
					CGDisplayModeRelease(mode);
					if (rate > 1.0) {
						return static_cast<f32>(rate);
					}
				}
			}
			const f32 screenMaxFps = screen ? ScreenMaxFramesPerSecond(screen) : ScreenMaxFramesPerSecond(displayId);
			return screenMaxFps > 1.0f ? screenMaxFps : 60.0f;
		}

		str ScreenDisplayName(NSScreen* screen, u32 index) {
			if (screen) {
				NSString* localized = screen.localizedName;
				if (localized && localized.length > 0) {
					return str(localized.UTF8String);
				}
			}
			return "Display " + std::to_string(index + 1);
		}

		NSRect BelowNotchScreenFrame(NSScreen* screen) {
			if (!screen) {
				return NSZeroRect;
			}
			NSRect frame = screen.frame;
			CGFloat safeTop = 0.0;
			if (@available(macOS 12.0, *)) {
				safeTop = screen.safeAreaInsets.top;
			}
			if (safeTop <= 0.0 || safeTop >= frame.size.height) {
				return frame;
			}
			const f32 scale = screen.backingScaleFactor > 0.0 ? static_cast<f32>(screen.backingScaleFactor) : 1.0f;
			const i32 targetWidthPx = static_cast<i32>(std::lround(frame.size.width * scale));
			const i32 maxHeightPx = static_cast<i32>(std::floor((frame.size.height - safeTop) * scale + 0.5));
			CGFloat belowHeightPt = frame.size.height - safeTop;
			const CGDirectDisplayID displayId = DisplayIdOfScreen(screen);
			if (displayId != kCGNullDirectDisplay) {
				// match a native below-notch mode so fullscreen bounds align with Screen::GetResolutions
				NSDictionary* options = @{(__bridge NSString*)kCGDisplayShowDuplicateLowResolutionModes : @YES};
				if (CFArrayRef modes = CGDisplayCopyAllDisplayModes(displayId, (__bridge CFDictionaryRef)options)) {
					i32 bestHeightPx = 0;
					const CFIndex count = CFArrayGetCount(modes);
					for (CFIndex i = 0; i < count; ++i) {
						CGDisplayModeRef mode = static_cast<CGDisplayModeRef>(const_cast<void*>(CFArrayGetValueAtIndex(modes, i)));
						if (!mode || !CGDisplayModeIsUsableForDesktopGUI(mode)) {
							continue;
						}
						const i32 modeWidthPx = static_cast<i32>(CGDisplayModeGetPixelWidth(mode));
						const i32 modeHeightPx = static_cast<i32>(CGDisplayModeGetPixelHeight(mode));
						const i32 modeWidthPt = static_cast<i32>(CGDisplayModeGetWidth(mode));
						if (modeWidthPx == targetWidthPx &&
							std::abs(modeWidthPt - static_cast<i32>(std::lround(frame.size.width))) <= 1 &&
							modeHeightPx > bestHeightPx && modeHeightPx <= maxHeightPx) {
							bestHeightPx = modeHeightPx;
						}
					}
					CFRelease(modes);
					if (bestHeightPx > 0) {
						belowHeightPt = static_cast<CGFloat>(bestHeightPx) / static_cast<CGFloat>(scale);
					}
				}
			}
			frame.size.height = belowHeightPt;
			return frame;
		}

	} // anonymous namespace

	f32 PrimaryScreenHeightPt() {
		@autoreleasepool {
			NSArray<NSScreen*>* screens = [NSScreen screens];
			if (screens.count > 0) {
				return static_cast<f32>(screens[0].frame.size.height);
			}
			return 1080.0f;
		}
	}

	f32 PrimaryScreenScale() {
		@autoreleasepool {
			NSArray<NSScreen*>* screens = [NSScreen screens];
			if (screens.count > 0 && screens[0].backingScaleFactor > 0.0) {
				return static_cast<f32>(screens[0].backingScaleFactor);
			}
			return 1.0f;
		}
	}

	f32 WindowBackingScale(NSWindow* nsWindow) {
		if (nsWindow) {
			const CGFloat factor = nsWindow.backingScaleFactor;
			if (factor > 0.0) {
				return static_cast<f32>(factor);
			}
		}
		return PrimaryScreenScale();
	}

	NSPoint TopLeftPxToCocoaOrigin(Vec2I topLeftPx, Vec2I outerSizePx, f32 scale) {
		const f32 safeScale = scale > 0.0f ? scale : 1.0f;
		const f32 primaryHeight = PrimaryScreenHeightPt();
		const CGFloat xPt = static_cast<CGFloat>(topLeftPx.x) / static_cast<CGFloat>(safeScale);
		const CGFloat yPt = static_cast<CGFloat>(primaryHeight) -
							static_cast<CGFloat>(topLeftPx.y + outerSizePx.y) / static_cast<CGFloat>(safeScale);
		return NSMakePoint(xPt, yPt);
	}

	Vec2I CocoaOriginToTopLeftPx(NSRect framePt, f32 scale) {
		const f32 safeScale = scale > 0.0f ? scale : 1.0f;
		const f32 primaryHeight = PrimaryScreenHeightPt();
		const i32 xPx = static_cast<i32>(std::lround(framePt.origin.x * safeScale));
		const i32 yPx = static_cast<i32>(std::lround((primaryHeight - (framePt.origin.y + framePt.size.height)) * safeScale));
		return {xPx, yPx};
	}

	NSRect TopLeftRectPxToCocoa(RectI rectPx, f32 scale) {
		const f32 safeScale = scale > 0.0f ? scale : 1.0f;
		const NSPoint origin = TopLeftPxToCocoaOrigin(rectPx.position, rectPx.size, safeScale);
		return NSMakeRect(origin.x, origin.y, static_cast<CGFloat>(rectPx.size.x) / static_cast<CGFloat>(safeScale),
						  static_cast<CGFloat>(rectPx.size.y) / static_cast<CGFloat>(safeScale));
	}

	RectI CocoaRectToTopLeftPx(NSRect rectPt, f32 scale) {
		const f32 safeScale = scale > 0.0f ? scale : 1.0f;
		const Vec2I pos = CocoaOriginToTopLeftPx(rectPt, safeScale);
		const i32 widthPx = static_cast<i32>(std::lround(rectPt.size.width * safeScale));
		const i32 heightPx = static_cast<i32>(std::lround(rectPt.size.height * safeScale));
		return {pos.x, pos.y, widthPx, heightPx};
	}

	MonitorInfo MonitorInfoFromScreen(NSScreen* screen, bool isPrimary) {
		MonitorInfo info;
		if (!screen) {
			info.id = 1;
			info.name = "Display";
			info.bounds = {0, 0, 1920, 1080};
			info.workArea = {0, 0, 1920, 1080};
			info.scale = 1.0f;
			info.refreshRate = 60.0f;
			info.primary = isPrimary;
			return info;
		}
		const CGDirectDisplayID displayId = DisplayIdOfScreen(screen);
		const f32 scale = screen.backingScaleFactor > 0.0 ? static_cast<f32>(screen.backingScaleFactor) : 1.0f;
		info.id = displayId != kCGNullDirectDisplay ? static_cast<u64>(displayId) : 1ull;
		info.name = ScreenDisplayName(screen, 0);
		info.scale = scale;
		info.bounds = CocoaRectToTopLeftPx(BelowNotchScreenFrame(screen), scale);
		info.workArea = CocoaRectToTopLeftPx(screen.visibleFrame, scale);
		info.refreshRate = DisplayRefreshRate(displayId, screen);
		info.primary = isPrimary;
		return info;
	}

	NSCursor* CursorForSystem(SystemCursor cursor) {
		switch (cursor) {
		case SystemCursor::IBeam:
			return [NSCursor IBeamCursor];
		case SystemCursor::Crosshair:
			return [NSCursor crosshairCursor];
		case SystemCursor::Hand:
			return [NSCursor pointingHandCursor];
		case SystemCursor::ResizeEW:
			return [NSCursor resizeLeftRightCursor];
		case SystemCursor::ResizeNS:
			return [NSCursor resizeUpDownCursor];
		case SystemCursor::ResizeNWSE:
			if (@available(macOS 15.0, *)) {
				return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopLeft
												  inDirections:NSCursorFrameResizeDirectionsAll];
			}
			return [NSCursor crosshairCursor];
		case SystemCursor::ResizeNESW:
			if (@available(macOS 15.0, *)) {
				return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopRight
												  inDirections:NSCursorFrameResizeDirectionsAll];
			}
			return [NSCursor crosshairCursor];
		case SystemCursor::ResizeAll:
			return [NSCursor openHandCursor];
		case SystemCursor::NotAllowed:
			return [NSCursor operationNotAllowedCursor];
		case SystemCursor::Arrow:
		case SystemCursor::Count:
			break;
		}
		return [NSCursor arrowCursor];
	}

	NSImage* BuildIconImage(std::span<const WindowIconImage> images) {
		NSImage* result = nil;
		i32 maxWidth = 0;
		i32 maxHeight = 0;
		for (const WindowIconImage& img : images) {
			if (!WindowInternal::IsUsableIcon(img)) {
				continue;
			}
			NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
																			pixelsWide:img.size.x
																			pixelsHigh:img.size.y
																		 bitsPerSample:8
																	   samplesPerPixel:4
																			  hasAlpha:YES
																			  isPlanar:NO
																		colorSpaceName:NSCalibratedRGBColorSpace
																		  bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
																		   bytesPerRow:img.size.x * 4
																		  bitsPerPixel:32];
			if (!rep || !rep.bitmapData) {
				continue;
			}
			const size_t byteCount = static_cast<size_t>(img.size.x) * static_cast<size_t>(img.size.y) * 4;
			std::memcpy(rep.bitmapData, img.rgba.data(), byteCount);
			if (!result) {
				result = [[NSImage alloc] initWithSize:NSMakeSize(img.size.x, img.size.y)];
			}
			[result addRepresentation:rep];
			maxWidth = Math::Max(maxWidth, img.size.x);
			maxHeight = Math::Max(maxHeight, img.size.y);
		}
		if (result && maxWidth > 0 && maxHeight > 0) {
			result.size = NSMakeSize(maxWidth, maxHeight);
		}
		return result;
	}

	void ResetSavedDisplayModes() {
		auto& saved = SavedDisplayModes();
		for (auto& [displayId, mode] : saved) {
			if (mode) {
				CGDisplaySetDisplayMode(static_cast<CGDirectDisplayID>(displayId), mode, nullptr);
				CGDisplayModeRelease(mode);
			}
		}
		saved.clear();
	}

	void SaveDisplayModeIfUnset(u64 monitorId, CGDirectDisplayID displayId) {
		auto& saved = SavedDisplayModes();
		if (!saved.contains(monitorId)) {
			if (CGDisplayModeRef current = CGDisplayCopyDisplayMode(displayId)) {
				saved.emplace(monitorId, current);
			}
		}
	}

	void RestoreSavedDisplayMode(u64 monitorId) {
		auto& saved = SavedDisplayModes();
		auto it = saved.find(monitorId);
		if (it == saved.end()) {
			return;
		}
		if (it->second) {
			CGDisplaySetDisplayMode(static_cast<CGDirectDisplayID>(monitorId), it->second, nullptr);
			CGDisplayModeRelease(it->second);
		}
		saved.erase(it);
	}

} // namespace Shalltear::MacOS

namespace Shalltear::WindowBackend {

	void EnumerateMonitors(Vector<MonitorInfo>& outMonitors) {
		outMonitors.clear();
		@autoreleasepool {
			MacOS::EnsureApplicationInitialized();
			NSArray<NSScreen*>* screens = [NSScreen screens];
			for (NSUInteger i = 0; i < screens.count; ++i) {
				outMonitors.push_back(MacOS::MonitorInfoFromScreen(screens[i], i == 0));
			}
			if (outMonitors.empty()) {
				outMonitors.push_back(MacOS::MonitorInfoFromScreen(nil, true));
			}
		}
	}

	void EnumerateDisplayModes(u64 monitorId, Vector<WindowInternal::DisplayMode>& outModes) {
		outModes.clear();
		const CGDirectDisplayID displayId = static_cast<CGDirectDisplayID>(monitorId);
		if (displayId == kCGNullDirectDisplay) {
			return;
		}
		@autoreleasepool {
			NSDictionary* options = @{(__bridge NSString*)kCGDisplayShowDuplicateLowResolutionModes : @YES};
			CFArrayRef modes = CGDisplayCopyAllDisplayModes(displayId, (__bridge CFDictionaryRef)options);
			if (!modes) {
				return;
			}
			const f32 fallbackRefreshRate = MacOS::ScreenMaxFramesPerSecond(displayId);
			auto addMode = [&](CGDisplayModeRef mode) {
				if (!mode) {
					return;
				}
				WindowInternal::DisplayMode entry;
				entry.sizePx = {static_cast<i32>(CGDisplayModeGetPixelWidth(mode)),
								static_cast<i32>(CGDisplayModeGetPixelHeight(mode))};
				const f64 rate = CGDisplayModeGetRefreshRate(mode);
				entry.refreshRate = rate > 1.0 ? static_cast<f32>(rate) : (fallbackRefreshRate > 1.0f ? fallbackRefreshRate : 60.0f);
				const bool seen = std::any_of(outModes.begin(), outModes.end(), [&](const WindowInternal::DisplayMode& other) {
					return other.sizePx == entry.sizePx && other.refreshRate == entry.refreshRate;
				});
				if (!seen && entry.sizePx.x > 0 && entry.sizePx.y > 0) {
					outModes.push_back(entry);
				}
			};
			if (CGDisplayModeRef currentMode = CGDisplayCopyDisplayMode(displayId)) {
				addMode(currentMode);
				CGDisplayModeRelease(currentMode);
			}
			const CFIndex count = CFArrayGetCount(modes);
			for (CFIndex i = 0; i < count; ++i) {
				CGDisplayModeRef mode = static_cast<CGDisplayModeRef>(const_cast<void*>(CFArrayGetValueAtIndex(modes, i)));
				if (!mode || !CGDisplayModeIsUsableForDesktopGUI(mode)) {
					continue;
				}
				addMode(mode);
			}
			CFRelease(modes);
			std::sort(outModes.begin(), outModes.end(), [](const WindowInternal::DisplayMode& a, const WindowInternal::DisplayMode& b) {
				if (a.sizePx.x != b.sizePx.x) {
					return a.sizePx.x > b.sizePx.x;
				}
				if (a.sizePx.y != b.sizePx.y) {
					return a.sizePx.y > b.sizePx.y;
				}
				return a.refreshRate > b.refreshRate;
			});
		}
	}

	bool SetDisplayMode(u64 monitorId, Vec2I sizePx, f32 refreshRate, bool testOnly) {
		const CGDirectDisplayID displayId = static_cast<CGDirectDisplayID>(monitorId);
		if (displayId == kCGNullDirectDisplay || sizePx.x <= 0 || sizePx.y <= 0) {
			return false;
		}
		auto modeMatches = [&](CGDisplayModeRef mode) -> bool {
			if (!mode) {
				return false;
			}
			const i32 width = static_cast<i32>(CGDisplayModeGetPixelWidth(mode));
			const i32 height = static_cast<i32>(CGDisplayModeGetPixelHeight(mode));
			if (width != sizePx.x || height != sizePx.y) {
				return false;
			}
			if (refreshRate > 0.0f) {
				const f64 rate = CGDisplayModeGetRefreshRate(mode);
				if (rate > 1.0 && std::fabs(rate - static_cast<f64>(refreshRate)) > 1.5) {
					return false;
				}
			}
			return true;
		};
		if (CGDisplayModeRef currentMode = CGDisplayCopyDisplayMode(displayId)) {
			const bool matchesCurrent = modeMatches(currentMode);
			CGDisplayModeRelease(currentMode);
			if (matchesCurrent) {
				return true;
			}
		}
		@autoreleasepool {
			NSDictionary* options = @{(__bridge NSString*)kCGDisplayShowDuplicateLowResolutionModes : @YES};
			CFArrayRef modes = CGDisplayCopyAllDisplayModes(displayId, (__bridge CFDictionaryRef)options);
			if (!modes) {
				return false;
			}
			CGDisplayModeRef matched = nullptr;
			const CFIndex count = CFArrayGetCount(modes);
			for (CFIndex i = 0; i < count; ++i) {
				CGDisplayModeRef mode = static_cast<CGDisplayModeRef>(const_cast<void*>(CFArrayGetValueAtIndex(modes, i)));
				if (!mode || !CGDisplayModeIsUsableForDesktopGUI(mode) || !modeMatches(mode)) {
					continue;
				}
				matched = mode;
				break;
			}
			if (!matched) {
				CFRelease(modes);
				return false;
			}
			if (testOnly) {
				CFRelease(modes);
				return true;
			}
			MacOS::SaveDisplayModeIfUnset(monitorId, displayId);
			const CGError err = CGDisplaySetDisplayMode(displayId, matched, nullptr);
			CFRelease(modes);
			return err == kCGErrorSuccess;
		}
	}

	void RestoreDisplayMode(u64 monitorId) {
		MacOS::RestoreSavedDisplayMode(monitorId);
	}

	Handle<Window> WindowAtPoint(Vec2I screenPx, Handle<Window> ignore) {
		@autoreleasepool {
			WindowInternal::SystemState& state = WindowInternal::GetState();
			NSArray<NSWindow*>* ordered = [NSApp orderedWindows];
			for (NSWindow* nsWin in ordered) {
				if (!nsWin.visible) {
					continue;
				}
				for (Window* candidate : state.windows) {
					if (!candidate || candidate->GetInstanceId() == ignore.GetInstanceId()) {
						continue;
					}
					Window::Impl* impl = WindowInternalAccess::GetImpl(*candidate);
					if (!impl || impl->nsWindow != nsWin || !impl->visible) {
						continue;
					}
					const RectI rect = candidate->GetRect();
					if (screenPx.x >= rect.position.x && screenPx.x < rect.position.x + rect.size.x &&
						screenPx.y >= rect.position.y && screenPx.y < rect.position.y + rect.size.y) {
						return Handle<Window>(candidate);
					}
				}
			}
			// fallback for visible windows not yet ordered into AppKit's list
			for (auto it = state.windows.rbegin(); it != state.windows.rend(); ++it) {
				Window* candidate = *it;
				if (!candidate || candidate->GetInstanceId() == ignore.GetInstanceId()) {
					continue;
				}
				if (!candidate->IsVisible() || candidate->IsMinimized()) {
					continue;
				}
				const RectI rect = candidate->GetRect();
				if (screenPx.x >= rect.position.x && screenPx.x < rect.position.x + rect.size.x &&
					screenPx.y >= rect.position.y && screenPx.y < rect.position.y + rect.size.y) {
					return Handle<Window>(candidate);
				}
			}
			return {};
		}
	}

	bool SetClipboardText(std::string_view utf8) {
		@autoreleasepool {
			NSPasteboard* pb = [NSPasteboard generalPasteboard];
			if (!pb) {
				return false;
			}
			[pb clearContents];
			NSString* text = [[NSString alloc] initWithBytes:utf8.data() length:utf8.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			return [pb setString:text forType:NSPasteboardTypeString] == YES;
		}
	}

	str GetClipboardText() {
		@autoreleasepool {
			NSPasteboard* pb = [NSPasteboard generalPasteboard];
			if (!pb) {
				return {};
			}
			NSString* text = [pb stringForType:NSPasteboardTypeString];
			if (!text) {
				return {};
			}
			const char* utf8 = text.UTF8String;
			return utf8 ? str(utf8) : str();
		}
	}

} // namespace Shalltear::WindowBackend
