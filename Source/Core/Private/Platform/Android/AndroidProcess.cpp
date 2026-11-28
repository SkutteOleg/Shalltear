#include "Platform/Process.h"

#include <dlfcn.h>

namespace Shalltear::Platform {

	str GetExecutablePath() {
		// /proc/self/exe = app_process in an app
		Dl_info info{};
		if (::dladdr(reinterpret_cast<const void*>(&GetExecutablePath), &info) == 0 || !info.dli_fname) {
			return {};
		}
		return info.dli_fname;
	}

	str GetUserDataDirectory() {
		return {};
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
