#include "Platform/LinuxKernel/LinuxSleep.h"

#include <cerrno>

#include <time.h>

namespace Shalltear::Platform {

	void SleepFor(f64 seconds) {
		timespec due{};
		::clock_gettime(CLOCK_MONOTONIC, &due);
		const f64 whole = static_cast<f64>(static_cast<i64>(seconds));
		due.tv_sec += static_cast<time_t>(whole);
		due.tv_nsec += static_cast<long>((seconds - whole) * 1.0e9);
		if (due.tv_nsec >= 1000000000l) {
			due.tv_nsec -= 1000000000l;
			++due.tv_sec;
		}
		while (::clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &due, nullptr) == EINTR) {
		}
	}

} // namespace Shalltear::Platform
