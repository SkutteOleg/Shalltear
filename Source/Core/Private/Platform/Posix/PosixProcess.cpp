#include "Platform/Process.h"

#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace Shalltear::Platform {

	bool AcquireStandardOutput(bool) {
		return true;
	}

	void PrepareConsoleOutput() {
	}

	void ToLocalTime(std::time_t time, std::tm& out) {
		::localtime_r(&time, &out);
	}

	i32 GetThreadId() {
		return static_cast<i32>(::syscall(SYS_gettid));
	}

} // namespace Shalltear::Platform
