#include "Platform/Posix/PosixSleep.h"

#include <algorithm>
#include <cerrno>

#include <time.h>
#if defined(__APPLE__)
#include <sys/event.h>
#include <unistd.h>
#endif

namespace Shalltear::Platform {

	namespace {

		constexpr f64 MAX_SLEEP_SECONDS = 1.0e7;
		constexpr i64 NS_PER_SECOND = 1000000000ll;

	} // anonymous namespace

	void SleepFor(f64 seconds) {
		if (seconds <= 0.0) {
			return;
		}
#if defined(__APPLE__)
		const i64 totalNs = static_cast<i64>(std::min(seconds, MAX_SLEEP_SECONDS) * 1.0e9);
		if (totalNs <= 0) {
			return;
		}
		timespec start{};
		::clock_gettime(CLOCK_MONOTONIC, &start);
		const i64 deadlineNs = static_cast<i64>(start.tv_sec) * NS_PER_SECOND + static_cast<i64>(start.tv_nsec) + totalNs;
		const int kq = ::kqueue();
		if (kq >= 0) {
			for (;;) {
				timespec now{};
				::clock_gettime(CLOCK_MONOTONIC, &now);
				const i64 remainNs = deadlineNs - (static_cast<i64>(now.tv_sec) * NS_PER_SECOND + static_cast<i64>(now.tv_nsec));
				if (remainNs <= 0) {
					break;
				}
				struct kevent64_s timer{};
				EV_SET64(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, remainNs, 0, 0, 0);
				struct kevent64_s fired{};
				const int rc = ::kevent64(kq, &timer, 1, &fired, 1, 0, nullptr);
				if (rc == -1 && errno != EINTR) {
					break;
				}
			}
			::close(kq);
			return;
		}
#endif
#if defined(TIMER_ABSTIME) && !defined(__APPLE__)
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
#else
		timespec remaining{};
		const f64 whole = static_cast<f64>(static_cast<i64>(seconds));
		remaining.tv_sec = static_cast<time_t>(whole);
		remaining.tv_nsec = static_cast<long>((seconds - whole) * 1.0e9);
		if (remaining.tv_nsec >= 1000000000l) {
			remaining.tv_nsec -= 1000000000l;
			++remaining.tv_sec;
		}
		while (::nanosleep(&remaining, &remaining) == -1 && errno == EINTR) {
		}
#endif
	}

} // namespace Shalltear::Platform
