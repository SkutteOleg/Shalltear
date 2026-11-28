#include "Platform/Process.h"

#include "Platform/Android/AndroidProcess.h"

#include <dlfcn.h>

namespace Shalltear::Platform {

	namespace {

		str& UserDataDirectory() {
			static str directory;
			return directory;
		}

	} // anonymous namespace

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
