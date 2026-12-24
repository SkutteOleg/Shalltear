#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Apple/AppleTestPlatform.h"
#include "Platform/MacOS/Window/MacOSWindowInternal.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

#include <libproc.h>
#include <signal.h>
#include <sys/wait.h>

@protocol ShalltearSyntheticEventSink <NSObject>
- (void)shalltearPostSyntheticEvent:(NSEvent*)event;
@end

namespace TestPlatform {

	using namespace Shalltear;

	struct LaunchedProcess {
		pid_t id = -1;
		bool reaped = false;
		i32 exitCode = -1;
	};

	namespace {

		void PostSynthetic(MacOS::SyntheticEventSubtype subtype, NSInteger data1, NSInteger data2) {
			@autoreleasepool {
				NSEvent* event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
													location:NSZeroPoint
											   modifierFlags:0
												   timestamp:0
												windowNumber:0
													 context:nil
													 subtype:static_cast<short>(subtype)
													   data1:data1
													   data2:data2];
				if (!event || !NSApp) {
					return;
				}
				id delegate = NSApp.delegate;
				if (delegate && [delegate respondsToSelector:@selector(shalltearPostSyntheticEvent:)]) {
					[(id<ShalltearSyntheticEventSink>)delegate shalltearPostSyntheticEvent:event];
				} else {
					[NSApp postEvent:event atStart:YES];
				}
			}
		}

		std::vector<IconImage> ExtractBitmapReps(NSImage* image) {
			std::vector<IconImage> out;
			if (!image) {
				return out;
			}
			for (NSImageRep* rep in image.representations) {
				if (![rep isKindOfClass:[NSBitmapImageRep class]]) {
					continue;
				}
				NSBitmapImageRep* bmp = static_cast<NSBitmapImageRep*>(rep);
				const i32 w = static_cast<i32>(bmp.pixelsWide);
				const i32 h = static_cast<i32>(bmp.pixelsHigh);
				if (w <= 0 || h <= 0 || !bmp.bitmapData) {
					continue;
				}
				const NSInteger rowBytes = bmp.bytesPerRow;
				const NSInteger bpp = bmp.bitsPerPixel / 8;
				if (bpp < 4 || rowBytes < w * 4) {
					continue;
				}
				IconImage img;
				img.size = {w, h};
				img.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
				const u8* src = bmp.bitmapData;
				const bool premultiplied = (bmp.bitmapFormat & NSBitmapFormatAlphaNonpremultiplied) == 0;
				for (i32 y = 0; y < h; ++y) {
					const u8* row = src + y * rowBytes;
					u8* dst = img.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
					if (!premultiplied && bpp == 4) {
						std::memcpy(dst, row, static_cast<size_t>(w) * 4);
					} else {
						for (i32 x = 0; x < w; ++x) {
							const u8 r = row[x * bpp + 0];
							const u8 g = row[x * bpp + 1];
							const u8 b = row[x * bpp + 2];
							const u8 a = row[x * bpp + 3];
							if (premultiplied && a > 0 && a < 255) {
								dst[x * 4 + 0] = static_cast<u8>(std::min<u32>(255, (static_cast<u32>(r) * 255 + a / 2) / a));
								dst[x * 4 + 1] = static_cast<u8>(std::min<u32>(255, (static_cast<u32>(g) * 255 + a / 2) / a));
								dst[x * 4 + 2] = static_cast<u8>(std::min<u32>(255, (static_cast<u32>(b) * 255 + a / 2) / a));
							} else {
								dst[x * 4 + 0] = r;
								dst[x * 4 + 1] = g;
								dst[x * 4 + 2] = b;
							}
							dst[x * 4 + 3] = a;
						}
					}
				}
				out.push_back(std::move(img));
			}
			return out;
		}

	} // anonymous namespace

	bool HasDisplay() {
		return CGMainDisplayID() != kCGNullDirectDisplay;
	}

	bool PostsInput() {
		return HasDisplay();
	}

	bool OpensMoreWindows() {
		return HasDisplay();
	}

	bool RunsEditor() {
		return true;
	}

	bool CompilesShaders() {
		return true;
	}

	bool RendersWithVulkan() {
		return false;
	}

	bool PresentsFrames() {
		return HasDisplay();
	}

	bool HasUserHome() {
		return true;
	}

	bool HasContentFolder() {
		return true;
	}

	bool BuildsCSharpPlayers() {
		return true;
	}

	bool IsExecutableRunning(const str& path) {
		std::error_code ec;
		const std::filesystem::path wanted = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
		if (ec || wanted.empty()) {
			return false;
		}
		const int needed = ::proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
		if (needed <= 0) {
			return false;
		}
		std::vector<pid_t> pids(static_cast<size_t>(needed) / sizeof(pid_t) + 64);
		const int filled = ::proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
		if (filled <= 0) {
			return false;
		}
		const size_t count = static_cast<size_t>(filled) / sizeof(pid_t);
		char candidatePath[PROC_PIDPATHINFO_MAXSIZE];
		for (size_t i = 0; i < count; ++i) {
			if (pids[i] <= 0) {
				continue;
			}
			if (::proc_pidpath(pids[i], candidatePath, sizeof(candidatePath)) <= 0) {
				continue;
			}
			std::error_code itemEc;
			if (std::filesystem::weakly_canonical(std::filesystem::path(candidatePath), itemEc) == wanted && !itemEc) {
				return true;
			}
		}
		return false;
	}

	void PostKey(Handle<Window> window, Key key, bool down, bool repeat) {
		if (!window.IsValid()) {
			return;
		}
		const u32 packed = static_cast<u32>(static_cast<u16>(key)) | (down ? (1u << 16) : 0u) | (repeat ? (1u << 17) : 0u);
		PostSynthetic(MacOS::SyntheticEventSubtype::Key, static_cast<NSInteger>(window.GetInstanceId()), static_cast<NSInteger>(packed));
	}

	void PostText(Handle<Window> window, char32_t codepoint) {
		if (!window.IsValid()) {
			return;
		}
		PostSynthetic(MacOS::SyntheticEventSubtype::Text, static_cast<NSInteger>(window.GetInstanceId()),
					  static_cast<NSInteger>(static_cast<u32>(codepoint)));
	}

	void PostMouseMove(Handle<Window> window, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		const u32 packed = static_cast<u32>(static_cast<u16>(static_cast<i16>(clientPx.x))) |
						   (static_cast<u32>(static_cast<u16>(static_cast<i16>(clientPx.y))) << 16);
		PostSynthetic(MacOS::SyntheticEventSubtype::MouseMove, static_cast<NSInteger>(window.GetInstanceId()),
					  static_cast<NSInteger>(packed));
	}

	void PostMouseButton(Handle<Window> window, MouseButton button, bool down, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		const u64 packed = static_cast<u64>(static_cast<u16>(static_cast<i16>(clientPx.x))) |
						   (static_cast<u64>(static_cast<u16>(static_cast<i16>(clientPx.y))) << 16) |
						   (static_cast<u64>(static_cast<u8>(button)) << 32) | (down ? (1ull << 40) : 0ull);
		PostSynthetic(MacOS::SyntheticEventSubtype::MouseButton, static_cast<NSInteger>(window.GetInstanceId()),
					  static_cast<NSInteger>(packed));
	}

	void PostMouseWheel(Handle<Window> window, Vec2 notches, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		const i16 wx = static_cast<i16>(std::lround(notches.x * 256.0f));
		const i16 wy = static_cast<i16>(std::lround(notches.y * 256.0f));
		const u64 packed = static_cast<u64>(static_cast<u16>(static_cast<i16>(clientPx.x))) |
						   (static_cast<u64>(static_cast<u16>(static_cast<i16>(clientPx.y))) << 16) |
						   (static_cast<u64>(static_cast<u16>(wx)) << 32) | (static_cast<u64>(static_cast<u16>(wy)) << 48);
		PostSynthetic(MacOS::SyntheticEventSubtype::MouseWheel, static_cast<NSInteger>(window.GetInstanceId()),
					  static_cast<NSInteger>(packed));
	}

	void PostFocus(Handle<Window> window, bool focused) {
		if (!window.IsValid()) {
			return;
		}
		PostSynthetic(MacOS::SyntheticEventSubtype::Focus, static_cast<NSInteger>(window.GetInstanceId()), focused ? 1 : 0);
	}

	void PostFocusMove(Handle<Window> from, Handle<Window> to) {
		if (!from.IsValid() || !to.IsValid()) {
			return;
		}
		PostSynthetic(MacOS::SyntheticEventSubtype::FocusMove, static_cast<NSInteger>(from.GetInstanceId()),
					  static_cast<NSInteger>(to.GetInstanceId()));
	}

	void PostClose(Handle<Window> window) {
		if (!window.IsValid()) {
			return;
		}
		PostSynthetic(MacOS::SyntheticEventSubtype::Close, static_cast<NSInteger>(window.GetInstanceId()), 0);
	}

	void PostWake(Handle<Window>) {
		PostSynthetic(MacOS::SyntheticEventSubtype::Wake, 0, 0);
	}

	str RedirectUserData(const str& directory) {
		const str previous = GetEnvironment("XDG_CONFIG_HOME");
		SetEnvironment("XDG_CONFIG_HOME", directory);
		return previous;
	}

	str GetSystemSearchPath() {
		return "/usr/bin:/bin";
	}

	str FindForeignDependency(const str& playerFile) {
		constexpr std::string_view ALLOWED_PREFIXES[] = {
			"/usr/lib/",
			"/System/Library/Frameworks/",
			"/System/Library/PrivateFrameworks/",
		};
		return Apple::FindNeededOutside(playerFile, ALLOWED_PREFIXES);
	}

	str StageExternalEditor(const str& root, str& outVariable) {
		const std::filesystem::path programs = std::filesystem::path(root) / "home" / ".local" / "bin";
		std::filesystem::create_directories(programs);
		std::ofstream stub(programs / "code", std::ios::binary);
		stub << "stub";
		stub.close();
		std::filesystem::permissions(programs / "code", std::filesystem::perms::owner_all);
		outVariable = "HOME";
		return (std::filesystem::path(root) / "home").generic_string();
	}

	LaunchedProcess* Launch(const str& commandLine) {
		const pid_t child = Apple::Spawn(commandLine);
		if (child < 0) {
			return nullptr;
		}
		auto* launched = new LaunchedProcess;
		launched->id = child;
		return launched;
	}

	void Terminate(LaunchedProcess* process) {
		if (!process) {
			return;
		}
		if (!process->reaped) {
			::kill(process->id, SIGKILL);
			int status = 0;
			::waitpid(process->id, &status, 0);
		}
		delete process;
	}

	bool WaitForExit(LaunchedProcess* process, u32 timeoutMs, i32& outExitCode) {
		if (!process) {
			return false;
		}
		if (!process->reaped) {
			process->reaped = Apple::WaitPid(process->id, timeoutMs, process->exitCode);
		}
		outExitCode = process->exitCode;
		return process->reaped;
	}

	bool WaitForWindow(LaunchedProcess* process, std::string_view title, u32 timeoutMs, str& outSeen) {
		outSeen.clear();
		if (!process || process->id <= 0) {
			return false;
		}
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		while (std::chrono::steady_clock::now() < deadline) {
			@autoreleasepool {
				CFArrayRef infoList = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
				if (infoList) {
					NSArray<NSDictionary*>* windows = (__bridge_transfer NSArray<NSDictionary*>*)infoList;
					for (NSDictionary* entry in windows) {
						NSNumber* ownerPid = entry[(__bridge NSString*)kCGWindowOwnerPID];
						if (!ownerPid || ownerPid.intValue != process->id) {
							continue;
						}
						NSNumber* layer = entry[(__bridge NSString*)kCGWindowLayer];
						if (layer && layer.intValue != 0) {
							continue;
						}
						NSDictionary* boundsDict = entry[(__bridge NSString*)kCGWindowBounds];
						CGRect bounds = CGRectZero;
						if (boundsDict && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsDict, &bounds)) {
							if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0) {
								continue;
							}
						}
						NSString* name = entry[(__bridge NSString*)kCGWindowName];
						str winTitle = name && name.UTF8String ? str(name.UTF8String) : str();
						// macOS redacts kCGWindowName for other processes without Screen Recording permission
						if (winTitle.empty()) {
							NSString* ownerName = entry[(__bridge NSString*)kCGWindowOwnerName];
							if (ownerName && ownerName.UTF8String) {
								winTitle = ownerName.UTF8String;
							} else if (NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:process->id];
									   app && app.localizedName && app.localizedName.UTF8String) {
								winTitle = app.localizedName.UTF8String;
							}
						}
						if (!winTitle.empty()) {
							if (!outSeen.empty()) {
								outSeen += ", ";
							}
							outSeen += winTitle;
						}
						if (title.empty() || winTitle.find(title) != str::npos) {
							return true;
						}
					}
				}
			}
			int status = 0;
			if (::waitpid(process->id, &status, WNOHANG) == process->id) {
				process->reaped = true;
				process->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
		}
		return false;
	}

	bool CloseWindow(LaunchedProcess* process) {
		if (!process || process->id <= 0 || process->reaped) {
			return false;
		}
		return ::kill(process->id, SIGTERM) == 0;
	}

	std::vector<IconImage> ReadWindowIcon(Handle<Window> window) {
		if (!window.IsValid()) {
			return {};
		}
		const NativeWindowHandle native = window->GetNativeHandle();
		if (native.system != NativeWindowSystem::Cocoa || !native.display) {
			return {};
		}
		@autoreleasepool {
			NSWindow* nsWindow = (__bridge NSWindow*)native.display;
			if (![nsWindow respondsToSelector:@selector(shalltearIconImage)]) {
				return {};
			}
			id value = [nsWindow valueForKey:@"shalltearIconImage"];
			if (![value isKindOfClass:[NSImage class]]) {
				return {};
			}
			return ExtractBitmapReps(static_cast<NSImage*>(value));
		}
	}

	std::vector<IconImage> ReadWindowIcon(LaunchedProcess* process) {
		if (!process || process->id <= 0) {
			return {};
		}
		@autoreleasepool {
			NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:process->id];
			NSURL* bundleURL = app ? app.bundleURL : nil;
			if (!bundleURL) {
				char exePath[PROC_PIDPATHINFO_MAXSIZE];
				if (::proc_pidpath(process->id, exePath, sizeof(exePath)) > 0) {
					const std::filesystem::path exe(exePath);
					if (exe.parent_path().filename() == "MacOS" && exe.parent_path().parent_path().filename() == "Contents") {
						const str bundlePath = exe.parent_path().parent_path().parent_path().generic_string();
						bundleURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:bundlePath.c_str()]];
					}
				}
			}
			if (bundleURL) {
				if (NSBundle* bundle = [NSBundle bundleWithURL:bundleURL]) {
					id iconValue = [bundle objectForInfoDictionaryKey:@"CFBundleIconFile"];
					if ([iconValue isKindOfClass:[NSString class]]) {
						NSString* iconName = static_cast<NSString*>(iconValue);
						NSString* iconPath = [iconName.pathExtension isEqualToString:@"icns"]
												 ? [bundle pathForResource:iconName ofType:nil]
												 : [bundle pathForResource:iconName ofType:@"icns"];
						if (iconPath.length > 0) {
							NSImage* icnsImage = [[NSImage alloc] initWithContentsOfFile:iconPath];
							std::vector<IconImage> reps = ExtractBitmapReps(icnsImage);
							if (!reps.empty()) {
								return reps;
							}
						}
					}
				}
			}
			if (!app || !app.icon) {
				return {};
			}
			return ExtractBitmapReps(app.icon);
		}
	}

	bool ShowsErrorDialogs() {
		return false;
	}

	DialogRun RunUntilErrorDialog(const str&, u32) {
		return {};
	}

} // namespace TestPlatform
