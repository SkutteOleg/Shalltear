#include "Platform/Process.h"

#include "Platform/Services.h"
#include "Platform/iOS/iOSBridge.h"

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <vector>

#include <mach-o/dyld.h>
#include <os/log.h>

namespace Shalltear::iOS {

	namespace {

		std::mutex _userDataMutex;
		str _userDataOverride;

		os_log_t SystemLog() {
			static os_log_t log = os_log_create("dev.shalltear.engine", "Shalltear");
			return log;
		}

		os_log_type_t ToSystemLogType(LogLevel level) {
			switch (level) {
			case LogLevel::Trace:
			case LogLevel::Debug:
				return OS_LOG_TYPE_DEBUG;
			case LogLevel::Info:
				return OS_LOG_TYPE_INFO;
			case LogLevel::Warn:
				return OS_LOG_TYPE_DEFAULT;
			case LogLevel::Error:
				return OS_LOG_TYPE_ERROR;
			case LogLevel::Fatal:
				return OS_LOG_TYPE_FAULT;
			default:
				return OS_LOG_TYPE_DEFAULT;
			}
		}

	} // anonymous namespace

	void SetUserDataDirectoryOverride(const str& directory) {
		std::lock_guard lock(_userDataMutex);
		_userDataOverride = directory;
	}

} // namespace Shalltear::iOS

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
		@autoreleasepool {
			NSString* home = NSHomeDirectory();
			if (home && home.UTF8String) {
				return str(home.UTF8String);
			}
		}
		if (const char* home = std::getenv("HOME"); home && *home) {
			return home;
		}
		return {};
	}

	str GetUserLanguage() {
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
		{
			std::lock_guard lock(iOS::_userDataMutex);
			if (!iOS::_userDataOverride.empty()) {
				return iOS::_userDataOverride;
			}
		}
		@autoreleasepool {
			NSArray<NSString*>* dirs = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
			if (dirs.count > 0 && dirs[0].UTF8String) {
				const str path(dirs[0].UTF8String);
				std::error_code ec;
				std::filesystem::create_directories(std::filesystem::path(path), ec);
				return path;
			}
			NSArray<NSString*>* docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
			if (docs.count > 0 && docs[0].UTF8String) {
				return str(docs[0].UTF8String);
			}
		}
		const str home = GetUserHomeDirectory();
		return home.empty() ? str() : home + "/Library/Application Support";
	}

	str GetUserPicturesDirectory() {
		@autoreleasepool {
			NSArray<NSString*>* docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
			if (docs.count > 0 && docs[0].UTF8String) {
				return str(docs[0].UTF8String);
			}
		}
		return {};
	}

	bool HasSystemLog() {
		return true;
	}

	void WriteSystemLog(LogLevel level, std::string_view line) {
		const str copy(line);
		os_log_with_type(iOS::SystemLog(), iOS::ToSystemLogType(level), "%{public}s", copy.c_str());
	}

	void WriteFatalSystemLog(std::string_view line) {
		const str copy(line);
		os_log_with_type(iOS::SystemLog(), OS_LOG_TYPE_FAULT, "%{public}s", copy.c_str());
	}

	bool Services::OpenURL(std::string_view url) {
		@autoreleasepool {
			if (!iOS::IsApplicationRunning()) {
				return false;
			}
			NSString* text = [[NSString alloc] initWithBytes:url.data() length:url.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			NSURL* target = [NSURL URLWithString:text];
			if (!target) {
				return false;
			}
			UIApplication* app = [UIApplication sharedApplication];
			if (!app || ![app canOpenURL:target]) {
				return false;
			}
			[app openURL:target options:@{} completionHandler:nil];
			return true;
		}
	}

	bool Services::ShowErrorDialog(std::string_view, std::string_view) {
		return false;
	}

} // namespace Shalltear::Platform
