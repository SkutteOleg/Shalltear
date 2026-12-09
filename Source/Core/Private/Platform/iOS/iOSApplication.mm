#include "Platform/iOS/iOSBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <vector>

namespace Shalltear::iOS {

	namespace {

		constexpr u32 MAX_ACTIVE_TOUCHES = 16;

		struct TouchSlot {
			__unsafe_unretained UITouch* touch = nil;
			u32 id = 0;
		};

		struct ApplicationHostState {
			int argc = 0;
			char** argv = nullptr;
			EntryFunction entry = nullptr;
			bool running = false;
			bool launched = false;
			__strong UIWindow* window = nil;
			__strong UIViewController* viewController = nil;
			__strong UIView* metalView = nil;
			UIInterfaceOrientationMask orientationMask = UIInterfaceOrientationMaskAll;
			TouchSlot touchSlots[MAX_ACTIVE_TOUCHES] = {};
			u32 nextTouchId = 1;
		};

		ApplicationHostState& HostState() {
			static ApplicationHostState state;
			return state;
		}

		UIScreen* ActiveScreen() {
			ApplicationHostState& state = HostState();
			if (state.window && state.window.windowScene && state.window.windowScene.screen) {
				return state.window.windowScene.screen;
			}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
			return [UIScreen mainScreen];
#pragma clang diagnostic pop
		}

		void ClearActiveTouches() {
			ApplicationHostState& state = HostState();
			for (TouchSlot& slot : state.touchSlots) {
				slot = {};
			}
		}

		u32 AssignTouchId(UITouch* touch, bool createIfMissing) {
			ApplicationHostState& state = HostState();
			for (TouchSlot& slot : state.touchSlots) {
				if (slot.touch == touch) {
					return slot.id;
				}
			}
			if (!createIfMissing) {
				return 0;
			}
			for (TouchSlot& slot : state.touchSlots) {
				if (!slot.touch) {
					slot.touch = touch;
					slot.id = state.nextTouchId++;
					if (state.nextTouchId == 0) {
						state.nextTouchId = 1;
					}
					return slot.id;
				}
			}
			return 0;
		}

		void ReleaseTouchId(UITouch* touch) {
			ApplicationHostState& state = HostState();
			for (TouchSlot& slot : state.touchSlots) {
				if (slot.touch == touch) {
					slot.touch = nil;
					slot.id = 0;
					return;
				}
			}
		}

		KeyMod ConvertKeyModifiers(UIKeyModifierFlags flags) {
			KeyMod mods = KeyMod::None;
			if (flags & UIKeyModifierShift) {
				mods = mods | KeyMod::Shift;
			}
			if (flags & UIKeyModifierControl) {
				mods = mods | KeyMod::Ctrl;
			}
			if (flags & UIKeyModifierAlternate) {
				mods = mods | KeyMod::Alt;
			}
			if (flags & UIKeyModifierCommand) {
				mods = mods | KeyMod::Super;
			}
			return mods;
		}

		void ForwardTouches(UIView* view, NSSet<UITouch*>* touches, TouchPhase phase) {
			const CGFloat scale = view.contentScaleFactor > 0.0 ? view.contentScaleFactor : 1.0;
			const bool begin = phase == TouchPhase::Began;
			const bool finish = phase == TouchPhase::Ended || phase == TouchPhase::Canceled;
			for (UITouch* touch in touches) {
				const u32 touchId = AssignTouchId(touch, begin);
				if (touchId == 0) {
					continue;
				}
				const CGPoint point = [touch locationInView:view];
				const Vec2I clientPx{
					static_cast<i32>(std::lround(point.x * scale)),
					static_cast<i32>(std::lround(point.y * scale)),
				};
				f32 pressure = 1.0f;
				if (touch.maximumPossibleForce > 0.0) {
					pressure = std::clamp(static_cast<f32>(touch.force / touch.maximumPossibleForce), 0.0f, 1.0f);
				}
				OnTouchEvent(touchId, phase, clientPx, pressure);
				if (finish) {
					ReleaseTouchId(touch);
				}
			}
		}

		void ForwardPresses(NSSet<UIPress*>* presses, bool down) {
			for (UIPress* press in presses) {
				UIKey* uiKey = press.key;
				if (!uiKey) {
					continue;
				}
				const Key key = KeyFromUsageCode(static_cast<i64>(uiKey.keyCode));
				const KeyMod mods = ConvertKeyModifiers(uiKey.modifierFlags);
				if (key != Key::Unknown) {
					OnKeyEvent(key, down, false, mods);
				}
				if (down && uiKey.characters && uiKey.characters.length > 0 &&
					(mods & (KeyMod::Ctrl | KeyMod::Super)) == KeyMod::None) {
					NSString* chars = uiKey.characters;
					NSUInteger index = 0;
					while (index < chars.length) {
						const unichar lead = [chars characterAtIndex:index];
						char32_t codepoint = lead;
						if (lead >= 0xD800 && lead <= 0xDBFF && index + 1 < chars.length) {
							const unichar trail = [chars characterAtIndex:index + 1];
							if (trail >= 0xDC00 && trail <= 0xDFFF) {
								codepoint = 0x10000u + ((static_cast<char32_t>(lead) - 0xD800u) << 10) +
											(static_cast<char32_t>(trail) - 0xDC00u);
								index += 2;
							} else {
								++index;
							}
						} else {
							++index;
						}
						if (codepoint >= 0x20 && codepoint != 0x7F && (codepoint < 0xF700 || codepoint > 0xF8FF)) {
							OnTextCodepoint(codepoint);
						}
					}
				}
			}
		}

		UIInterfaceOrientationMask OrientationToMask(ScreenOrientation orientation) {
			switch (orientation) {
			case ScreenOrientation::Portrait:
				return UIInterfaceOrientationMaskPortrait;
			case ScreenOrientation::PortraitUpsideDown:
				return UIInterfaceOrientationMaskPortraitUpsideDown;
			case ScreenOrientation::LandscapeLeft:
				return UIInterfaceOrientationMaskLandscapeRight;
			case ScreenOrientation::LandscapeRight:
				return UIInterfaceOrientationMaskLandscapeLeft;
			case ScreenOrientation::AutoRotation:
			default:
				return UIInterfaceOrientationMaskAll;
			}
		}

	} // anonymous namespace

} // namespace Shalltear::iOS

@interface ShalltearMetalView : UIView
@end

@implementation ShalltearMetalView

+ (Class)layerClass {
	return [CAMetalLayer class];
}

- (instancetype)initWithFrame:(CGRect)frame {
	self = [super initWithFrame:frame];
	if (self) {
		self.multipleTouchEnabled = YES;
		self.userInteractionEnabled = YES;
		self.backgroundColor = [UIColor blackColor];
	}
	return self;
}

- (void)layoutSubviews {
	[super layoutSubviews];
	UIScreen* screen = Shalltear::iOS::ActiveScreen();
	const CGFloat scale = screen ? screen.nativeScale : 1.0;
	self.contentScaleFactor = scale;
	if ([self.layer isKindOfClass:[CAMetalLayer class]]) {
		CAMetalLayer* metalLayer = static_cast<CAMetalLayer*>(self.layer);
		metalLayer.contentsScale = scale;
		metalLayer.drawableSize = CGSizeMake(std::max<CGFloat>(1.0, self.bounds.size.width * scale),
											 std::max<CGFloat>(1.0, self.bounds.size.height * scale));
	}
	Shalltear::iOS::OnViewResized();
	Shalltear::iOS::OnSafeAreaChanged();
}

- (void)safeAreaInsetsDidChange {
	[super safeAreaInsetsDidChange];
	Shalltear::iOS::OnSafeAreaChanged();
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardTouches(self, touches, Shalltear::TouchPhase::Began);
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardTouches(self, touches, Shalltear::TouchPhase::Moved);
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardTouches(self, touches, Shalltear::TouchPhase::Ended);
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardTouches(self, touches, Shalltear::TouchPhase::Canceled);
}

- (void)pressesBegan:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardPresses(presses, true);
}

- (void)pressesEnded:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardPresses(presses, false);
}

- (void)pressesCancelled:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
	(void)event;
	Shalltear::iOS::ForwardPresses(presses, false);
}

@end

@interface ShalltearRootViewController : UIViewController
@end

@implementation ShalltearRootViewController

- (void)loadView {
	UIScreen* screen = Shalltear::iOS::ActiveScreen();
	const CGRect bounds = screen ? screen.bounds : CGRectMake(0, 0, 390, 844);
	ShalltearMetalView* metalView = [[ShalltearMetalView alloc] initWithFrame:bounds];
	metalView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	self.view = metalView;
	Shalltear::iOS::HostState().metalView = metalView;
}

- (BOOL)prefersStatusBarHidden {
	return YES;
}

- (BOOL)prefersHomeIndicatorAutoHidden {
	return YES;
}

- (UIInterfaceOrientationMask)supportedInterfaceOrientations {
	return Shalltear::iOS::HostState().orientationMask;
}

- (void)viewSafeAreaInsetsDidChange {
	[super viewSafeAreaInsetsDidChange];
	Shalltear::iOS::OnSafeAreaChanged();
}

@end

@interface ShalltearAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation ShalltearAppDelegate

- (BOOL)application:(UIApplication*)application didFinishLaunchingWithOptions:(NSDictionary*)launchOptions {
	(void)launchOptions;
	Shalltear::iOS::ApplicationHostState& state = Shalltear::iOS::HostState();
	state.running = true;

	UIWindow* window = nil;
	for (UIScene* scene in application.connectedScenes) {
		if ([scene isKindOfClass:[UIWindowScene class]]) {
			window = [[UIWindow alloc] initWithWindowScene:static_cast<UIWindowScene*>(scene)];
			break;
		}
	}
	if (!window) {
		UIScreen* screen = Shalltear::iOS::ActiveScreen();
		const CGRect bounds = screen ? screen.bounds : CGRectMake(0, 0, 390, 844);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		window = [[UIWindow alloc] initWithFrame:bounds];
#pragma clang diagnostic pop
	}

	ShalltearRootViewController* root = [[ShalltearRootViewController alloc] init];
	window.rootViewController = root;
	[window makeKeyAndVisible];

	state.window = window;
	state.viewController = root;
	if ([root.view isKindOfClass:[ShalltearMetalView class]]) {
		state.metalView = root.view;
		[root.view layoutIfNeeded];
	}

	// launch on a runloop timer rather than the serial main GCD queue so UIKit dispatches continue running during Pump()
	if (!state.launched && state.entry) {
		state.launched = true;
		[self performSelector:@selector(runShalltearEntry) withObject:nil afterDelay:0.0];
	}
	return YES;
}

- (void)runShalltearEntry {
	Shalltear::iOS::ApplicationHostState& state = Shalltear::iOS::HostState();
	const int exitCode = state.entry ? state.entry(state.argc, state.argv) : 0;
	std::printf("\nSHALLTEAR_IOS_EXIT=%d\n", exitCode);
	std::fflush(stdout);
	std::fflush(stderr);
	// let simctl --console-pty drain final output before closing the slave PTY
	::usleep(50000);
	::_exit(exitCode);
}

- (void)applicationWillResignActive:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::ClearActiveTouches();
	Shalltear::iOS::OnAppActiveChanged(false);
}

- (void)applicationDidBecomeActive:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::OnAppActiveChanged(true);
}

- (void)applicationDidEnterBackground:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::OnAppBackgroundChanged(true);
}

- (void)applicationWillEnterForeground:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::OnAppBackgroundChanged(false);
}

- (void)applicationDidReceiveMemoryWarning:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::OnAppMemoryLow();
}

- (void)applicationWillTerminate:(UIApplication*)application {
	(void)application;
	Shalltear::iOS::OnAppWillTerminate();
}

@end

namespace Shalltear::iOS {

	int RunApplication(int argc, char** argv, EntryFunction entry) {
		ApplicationHostState& state = HostState();
		if (state.running) {
			return entry ? entry(argc, argv) : 0;
		}
		state.argc = argc;
		state.argv = argv;
		state.entry = entry;
		@autoreleasepool {
			return UIApplicationMain(argc, argv, nil, NSStringFromClass([ShalltearAppDelegate class]));
		}
	}

	bool IsApplicationRunning() {
		return HostState().running;
	}

	void* GetMetalLayer() {
		ApplicationHostState& state = HostState();
		if (state.metalView && [state.metalView.layer isKindOfClass:[CAMetalLayer class]]) {
			return (__bridge void*)state.metalView.layer;
		}
		return nullptr;
	}

	void* GetUIWindow() {
		return (__bridge void*)HostState().window;
	}

	void* GetRootViewController() {
		return (__bridge void*)HostState().viewController;
	}

	Vec2I GetDrawableSizePx() {
		ApplicationHostState& state = HostState();
		if (state.metalView) {
			const CGFloat scale = state.metalView.contentScaleFactor > 0.0 ? state.metalView.contentScaleFactor : 1.0;
			const i32 width = std::max<i32>(1, static_cast<i32>(std::lround(state.metalView.bounds.size.width * scale)));
			const i32 height = std::max<i32>(1, static_cast<i32>(std::lround(state.metalView.bounds.size.height * scale)));
			return {width, height};
		}
		UIScreen* screen = ActiveScreen();
		if (screen) {
			const CGRect bounds = screen.nativeBounds;
			return {std::max<i32>(1, static_cast<i32>(std::lround(bounds.size.width))),
					std::max<i32>(1, static_cast<i32>(std::lround(bounds.size.height)))};
		}
		return {390, 844};
	}

	f32 GetContentScale() {
		ApplicationHostState& state = HostState();
		if (state.metalView && state.metalView.contentScaleFactor > 0.0) {
			return static_cast<f32>(state.metalView.contentScaleFactor);
		}
		UIScreen* screen = ActiveScreen();
		return screen && screen.nativeScale > 0.0 ? static_cast<f32>(screen.nativeScale) : 1.0f;
	}

	f32 GetDisplayRefreshRate() {
		UIScreen* screen = ActiveScreen();
		if (screen && screen.maximumFramesPerSecond > 0) {
			return static_cast<f32>(screen.maximumFramesPerSecond);
		}
		return 60.0f;
	}

	void SetPreferredOrientation(ScreenOrientation orientation) {
		@autoreleasepool {
			ApplicationHostState& state = HostState();
			state.orientationMask = OrientationToMask(orientation);
			if (state.viewController) {
				[state.viewController setNeedsUpdateOfSupportedInterfaceOrientations];
			}
			UIWindowScene* scene = state.window ? state.window.windowScene : nil;
			if (scene) {
				UIWindowSceneGeometryPreferencesIOS* prefs =
					[[UIWindowSceneGeometryPreferencesIOS alloc] initWithInterfaceOrientations:state.orientationMask];
				[scene requestGeometryUpdateWithPreferences:prefs errorHandler:nil];
			}
		}
	}

	ScreenOrientation GetCurrentOrientation(Vec2I fallbackSizePx) {
		ApplicationHostState& state = HostState();
		UIWindowScene* scene = state.window ? state.window.windowScene : nil;
		if (scene) {
			switch (scene.interfaceOrientation) {
			case UIInterfaceOrientationPortrait:
				return ScreenOrientation::Portrait;
			case UIInterfaceOrientationPortraitUpsideDown:
				return ScreenOrientation::PortraitUpsideDown;
			case UIInterfaceOrientationLandscapeLeft:
				return ScreenOrientation::LandscapeRight;
			case UIInterfaceOrientationLandscapeRight:
				return ScreenOrientation::LandscapeLeft;
			default:
				break;
			}
		}
		return fallbackSizePx.y > fallbackSizePx.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft;
	}

} // namespace Shalltear::iOS

namespace Shalltear {

	void Application::Quit() {
		const Handle<Window> primary = WindowSystem::GetPrimaryWindow();
		if (primary.IsValid()) {
			WindowEvents::CloseRequested.Publish(EventBus::GetGlobal(), WindowCloseRequestedEvent{primary});
		}
	}

	NativeApplicationHandle Application::GetNativeHandle() {
		return {};
	}

} // namespace Shalltear

extern "C" SHALLTEAR_CORE_API int ShalltearRunApplication(int argc, char** argv, int (*entry)(int, char**)) {
	return Shalltear::iOS::RunApplication(argc, argv, entry);
}
