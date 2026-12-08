#include "Platform/Process.h"

#include <pthread.h>

namespace Shalltear::Platform {

	i32 GetThreadId() {
		u64 threadId = 0;
		::pthread_threadid_np(nullptr, &threadId);
		return static_cast<i32>(threadId);
	}

	u32 GetJobWorkerLimit() {
		return UINT32_MAX;
	}

} // namespace Shalltear::Platform
