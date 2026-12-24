#include "Platform/Process.h"

#include "Platform/Services.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#include <mach-o/dyld.h>
#include <pwd.h>
#include <unistd.h>

namespace Shalltear::Platform {

	str GetExecutablePath() {
		uint32_t size = 1024;
		std::vector<char> buffer(size);
		if (::_NSGetExecutablePath(buffer.data(), &size) != 0) {
			buffer.resize(size);
			if (::_NSGetExecutablePath(buffer.data(), &size) != 0) {
				return {};
			}
		}
		std::error_code ec;
		const std::filesystem::path resolved = std::filesystem::weakly_canonical(std::filesystem::path(buffer.data()), ec);
		return ec ? str(buffer.data()) : resolved.generic_string();
	}

	str GetUserHomeDirectory() {
		if (const char* home = std::getenv("HOME"); home && *home) {
			return home;
		}
		if (const passwd* entry = ::getpwuid(::getuid()); entry && entry->pw_dir) {
			return entry->pw_dir;
		}
		return {};
	}

	str GetUserLanguage() {
		for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
			if (const char* value = std::getenv(name); value && *value) {
				return value;
			}
		}
		CFArrayRef languages = CFLocaleCopyPreferredLanguages();
		if (languages) {
			str result;
			if (CFArrayGetCount(languages) > 0) {
				auto first = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, 0));
				char buffer[128] = {};
				if (first && CFStringGetCString(first, buffer, sizeof(buffer), kCFStringEncodingUTF8)) {
					result = buffer;
				}
			}
			CFRelease(languages);
			return result;
		}
		return {};
	}

	str GetUserDataDirectory() {
		if (const char* overrideDir = std::getenv("XDG_CONFIG_HOME"); overrideDir && overrideDir[0] == '/') {
			return overrideDir;
		}
		const str home = GetUserHomeDirectory();
		return home.empty() ? str() : home + "/Library/Application Support";
	}

	str GetUserPicturesDirectory() {
		const str home = GetUserHomeDirectory();
		return home.empty() ? str() : home + "/Pictures";
	}

	bool HasSystemLog() {
		return false;
	}

	void WriteSystemLog(LogLevel, std::string_view) {
	}

	void WriteFatalSystemLog(std::string_view) {
	}

	bool Services::OpenURL(std::string_view url) {
		@autoreleasepool {
			NSString* text = [[NSString alloc] initWithBytes:url.data() length:url.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			NSURL* target = [NSURL URLWithString:text];
			if (!target) {
				return false;
			}
			return [[NSWorkspace sharedWorkspace] openURL:target] == YES;
		}
	}

	bool Services::ShowErrorDialog(std::string_view title, std::string_view text) {
		if (CGMainDisplayID() == kCGNullDirectDisplay) {
			return false;
		}
		__block bool shown = false;
		void (^present)() = ^{
		  @autoreleasepool {
			  NSString* caption = [[NSString alloc] initWithBytes:title.data() length:title.size() encoding:NSUTF8StringEncoding];
			  NSString* message = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
			  if (!caption || !message) {
				  return;
			  }
			  [NSApplication sharedApplication];
			  NSAlert* alert = [[NSAlert alloc] init];
			  alert.alertStyle = NSAlertStyleCritical;
			  alert.messageText = caption;
			  alert.informativeText = message;
			  [alert addButtonWithTitle:@"OK"];
			  [alert runModal];
			  shown = true;
		  }
		};
		if ([NSThread isMainThread]) {
			present();
		} else {
			dispatch_sync(dispatch_get_main_queue(), present);
		}
		return shown;
	}

} // namespace Shalltear::Platform
