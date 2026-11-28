#include "Platform/Process.h"

#include "Platform/Android/AndroidProcess.h"

#include <algorithm>

#include <android/log.h>
#include <dlfcn.h>

namespace Shalltear::Platform {

	namespace {

		// logger drops what is past ~4 KB of a line
		constexpr size_t SYSTEM_LOG_PART = 4000;

		str& UserDataDirectory() {
			static str directory;
			return directory;
		}

		int ToPriority(LogLevel level) {
			switch (level) {
			case LogLevel::Trace:
				return ANDROID_LOG_VERBOSE;
			case LogLevel::Debug:
				return ANDROID_LOG_DEBUG;
			case LogLevel::Info:
				return ANDROID_LOG_INFO;
			case LogLevel::Warn:
				return ANDROID_LOG_WARN;
			case LogLevel::Error:
				return ANDROID_LOG_ERROR;
			case LogLevel::Fatal:
				return ANDROID_LOG_FATAL;
			default:
				return ANDROID_LOG_INFO;
			}
		}

	} // anonymous namespace

	bool HasSystemLog() {
		return true;
	}

	void WriteSystemLog(LogLevel level, std::string_view line) {
		const int priority = ToPriority(level);
		size_t at = 0;
		do {
			const size_t cut = std::min(line.size(), at + SYSTEM_LOG_PART);
			size_t end = cut;
			while (end < line.size() && end > at && (static_cast<u8>(line[end]) & 0xC0) == 0x80) {
				--end;
			}
			if (end == at) {
				end = cut;
			}
			const str part(line.substr(at, end - at));
			::__android_log_write(priority, "Shalltear", part.c_str());
			at = end;
		} while (at < line.size());
	}

	void SetUserDataDirectory(const str& directory) {
		UserDataDirectory() = directory;
	}

	str GetExecutablePath() {
		// /proc/self/exe = app_process in an app
		Dl_info info{};
		if (::dladdr(reinterpret_cast<const void*>(&GetExecutablePath), &info) == 0 || !info.dli_fname) {
			return {};
		}
		return info.dli_fname;
	}

	str GetUserDataDirectory() {
		return UserDataDirectory();
	}

	str GetUserHomeDirectory() {
		return {};
	}

	str GetUserPicturesDirectory() {
		return {};
	}

	str GetUserLanguage() {
		return {};
	}

} // namespace Shalltear::Platform
