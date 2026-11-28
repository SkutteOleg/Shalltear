#include "Platform/Services.h"

#include "Jobs/JobSystemInternal.h"
#include "Platform/Android/AndroidFrameTimeline.h"
#include "Platform/Process.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include <cmath>
#include <cstdlib>

#include <android/performance_hint.h>
#include <android/thermal.h>
#include <android/trace.h>

namespace Shalltear::Platform::Services {

	namespace {

		// headroom read faster than once a second is NaN
		constexpr i64 THERMAL_PERIOD_NANOS = 1'000'000'000;
		constexpr f32 THERMAL_LEVELS[] = {0.5f, 0.75f, 1.0f};
		constexpr const char* THERMAL_NAMES[] = {"cool", "warm", "hot, near throttling", "throttled"};

		struct PerformanceState {
			APerformanceHintSession* session = nullptr;
			i32 sessionThread = 0;
			i64 targetNanos = 0;
			AThermalManager* thermal = nullptr;
			bool thermalAcquired = false;
			bool thermalMissing = false;
			i64 nextThermalNanos = 0;
			i32 thermalLevel = -1;
		};

		PerformanceState _performance;

		void OpenSession(i64 targetNanos) {
			if (_performance.session) {
				::APerformanceHint_closeSession(_performance.session);
				_performance.session = nullptr;
			}
			_performance.sessionThread = GetThreadId();
			Vector<i32> threads{GetMemoryResource(MemTag::Platform)};
			JobSystemInternal::GetWorkerThreadIds(threads);
			threads.insert(threads.begin(), _performance.sessionThread);
			APerformanceHintManager* manager = ::APerformanceHint_getManager();
			_performance.session = manager ? ::APerformanceHint_createSession(manager, threads.data(), threads.size(), targetNanos) : nullptr;
			_performance.targetNanos = targetNanos;
			if (_performance.session) {
				SLT_LOG_INFO("Platform", "performance hint session over the game thread and {} job worker(s), target {:.2f} ms", threads.size() - 1,
							 static_cast<f64>(targetNanos) * 1.0e-6);
			} else {
				SLT_LOG_INFO("Platform", "no performance hint session (the device has none)");
			}
		}

		void ReadThermal() {
			const i64 now = Android::GetMonotonicNanos();
			if (now < _performance.nextThermalNanos) {
				return;
			}
			_performance.nextThermalNanos = now + THERMAL_PERIOD_NANOS;
			if (!_performance.thermalAcquired) {
				_performance.thermalAcquired = true;
				_performance.thermal = ::AThermal_acquireManager();
			}
			if (!_performance.thermal) {
				return;
			}
			const f32 headroom = ::AThermal_getThermalHeadroom(_performance.thermal, 0);
			if (std::isnan(headroom)) {
				if (_performance.thermalLevel < 0 && !_performance.thermalMissing) {
					_performance.thermalMissing = true;
					SLT_LOG_INFO("Platform", "no thermal headroom reading (the device has none)");
				}
				return;
			}
			i32 level = 0;
			while (level < static_cast<i32>(std::size(THERMAL_LEVELS)) && headroom >= THERMAL_LEVELS[level]) {
				++level;
			}
			if (level != _performance.thermalLevel) {
				_performance.thermalLevel = level;
				SLT_LOG_INFO("Platform", "thermal headroom {:.2f}: {}", headroom, THERMAL_NAMES[level]);
			}
		}

	} // anonymous namespace

	void ReportFrameWork(f64 workSeconds, f64 targetSeconds) {
		const i64 target = static_cast<i64>(targetSeconds * 1.0e9);
		const i64 work = static_cast<i64>(workSeconds * 1.0e9);
		// a 2nd game run in this process has new threads
		if (target > 0 && _performance.sessionThread != GetThreadId()) {
			OpenSession(target);
		}
		if (_performance.session && target > 0 && work > 0) {
			if (std::llabs(target - _performance.targetNanos) * 100 > _performance.targetNanos) {
				::APerformanceHint_updateTargetWorkDuration(_performance.session, target);
				_performance.targetNanos = target;
			}
			::APerformanceHint_reportActualWorkDuration(_performance.session, work);
		}
		ReadThermal();
	}

	bool IsSystemTracing() {
		return ::ATrace_isEnabled();
	}

	void BeginTraceSection(const char* name) {
		::ATrace_beginSection(name);
	}

	void EndTraceSection() {
		::ATrace_endSection();
	}

} // namespace Shalltear::Platform::Services
