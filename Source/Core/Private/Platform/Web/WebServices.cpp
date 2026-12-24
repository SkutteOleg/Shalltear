#include "Platform/Services.h"

#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <atomic>
#include <cmath>

extern "C" {
Shalltear::i32 ShalltearHostHasAPI(Shalltear::i32 kind);
void ShalltearHostKeepAwake(Shalltear::i32 on);
void ShalltearHostVibrate(Shalltear::i32 milliseconds);
void ShalltearHostSensors(Shalltear::i32 on, void* slots);
Shalltear::i32 ShalltearHostRequestText(Shalltear::i32 kind, const char* text);
Shalltear::i32 ShalltearHostShowErrorDialog(const char* title, const char* text);
Shalltear::i32 ShalltearHostTracing();
void ShalltearHostTraceBegin(const char* name);
void ShalltearHostTraceEnd();
}

namespace Shalltear::Platform::Services {

	namespace {

		// must match ShalltearPage.js's constants
		enum class PageAPI : i32 {
			Vibrate = 1,
			Accelerometer = 2,
			Gyroscope = 3,
			WakeLock = 4,
		};

		// written by ShalltearPage.js: a sequence (odd while written), accelerometer then gyroscope
		struct SensorSlots {
			std::atomic<u32> sequence{0};
			std::atomic<f32> values[6] = {};
		};
		static_assert(sizeof(SensorSlots) == 28);

		constexpr i32 SEQUENCE_TRIES = 16;

		constinit SensorSlots _sensors;
		bool _wakeReported = false;

		bool Has(PageAPI api) {
			return ShalltearHostHasAPI(static_cast<i32>(api)) != 0;
		}

	} // anonymous namespace

	ScreenOrientation GetOrientation(Vec2I windowSizePx) {
		return windowSizePx.y > windowSizePx.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft;
	}

	void SetOrientation(ScreenOrientation) {
	}

	void SetKeepAwake(bool keepAwake) {
		if (keepAwake && !Has(PageAPI::WakeLock)) {
			if (!_wakeReported) {
				_wakeReported = true;
				SLT_LOG_INFO("Platform", "this browser can't keep the screen awake (no Wake Lock API)");
			}
			return;
		}
		ShalltearHostKeepAwake(keepAwake ? 1 : 0);
	}

	bool HasVibrator() {
		return Has(PageAPI::Vibrate);
	}

	void Vibrate(f32 seconds, f32) {
		ShalltearHostVibrate(std::max<i32>(1, static_cast<i32>(std::lround(seconds * 1000.0f))));
	}

	void CancelVibration() {
		ShalltearHostVibrate(0);
	}

	bool HasSensor(Sensor sensor) {
		return Has(sensor == Sensor::Accelerometer ? PageAPI::Accelerometer : PageAPI::Gyroscope);
	}

	void SetSensorsEnabled(bool enabled) {
		ShalltearHostSensors(enabled ? 1 : 0, &_sensors);
		if (!enabled) {
			for (std::atomic<f32>& value : _sensors.values) {
				value.store(0.0f, std::memory_order_relaxed);
			}
		}
	}

	Vec3 ReadSensor(Sensor sensor) {
		const size_t first = sensor == Sensor::Accelerometer ? 0 : 3;
		for (i32 attempt = 0; attempt < SEQUENCE_TRIES; ++attempt) {
			const u32 before = _sensors.sequence.load(std::memory_order_acquire);
			if ((before & 1u) != 0) {
				continue;
			}
			const Vec3 value{_sensors.values[first].load(std::memory_order_relaxed), _sensors.values[first + 1].load(std::memory_order_relaxed),
							 _sensors.values[first + 2].load(std::memory_order_relaxed)};
			std::atomic_thread_fence(std::memory_order_acquire);
			if (_sensors.sequence.load(std::memory_order_relaxed) == before) {
				return value;
			}
		}
		return {};
	}

	PermissionStatus GetPermissionStatus(std::string_view) {
		return PermissionStatus::Granted;
	}

	void RequestPermission(std::string_view name) {
		PermissionEvents::Answered.Publish(EventBus::GetGlobal(), PermissionAnsweredEvent{str(name), PermissionStatus::Granted});
	}

	bool OpenURL(std::string_view url) {
		const str text(url);
		return ShalltearHostRequestText(static_cast<i32>(Web::PageRequest::OpenURL), text.c_str()) != 0;
	}

	bool ShowErrorDialog(std::string_view title, std::string_view text) {
		return ShalltearHostShowErrorDialog(str(title).c_str(), str(text).c_str()) != 0;
	}

	void ReportFrameWork(f64, f64) {
	}

	bool IsSystemTracing() {
		static const bool tracing = ShalltearHostTracing() != 0;
		return tracing;
	}

	void BeginTraceSection(const char* name) {
		ShalltearHostTraceBegin(name);
	}

	void EndTraceSection() {
		ShalltearHostTraceEnd();
	}

} // namespace Shalltear::Platform::Services
