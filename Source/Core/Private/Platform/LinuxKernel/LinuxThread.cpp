#include "Platform/Process.h"

#include <sys/syscall.h>
#include <unistd.h>

namespace Shalltear::Platform {

	i32 GetThreadId() {
		return static_cast<i32>(::syscall(SYS_gettid));
	}

	u32 GetJobWorkerLimit() {
		return UINT32_MAX;
	}

} // namespace Shalltear::Platform
