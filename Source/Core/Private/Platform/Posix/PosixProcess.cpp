#include "Platform/Process.h"

#include <time.h>

namespace Shalltear::Platform {

	bool AcquireStandardOutput(bool) {
		return true;
	}

	void PrepareConsoleOutput() {
	}

	void ToLocalTime(std::time_t time, std::tm& out) {
		::localtime_r(&time, &out);
	}

} // namespace Shalltear::Platform
