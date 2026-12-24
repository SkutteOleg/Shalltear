#include "Platform/Android/AndroidServices.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Services.h"

#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

#include <android/looper.h>
#include <android/sensor.h>

namespace Shalltear::Android {

	namespace {

		constexpr i32 SENSOR_PERIOD_MICROSECONDS = 16667;
		constexpr int SENSOR_LOOPER_IDENT = 3;
		constexpr i32 SENSOR_COUNT = 2;

		struct SensorState {
			ASensorManager* manager = nullptr;
			const ASensor* sensors[SENSOR_COUNT] = {};
			ASensorEventQueue* queue = nullptr;
			bool looked = false;
			bool enabled = false;
			bool paused = false;
			Vec3 values[SENSOR_COUNT] = {};
		};

		SensorState _sensors;

		str PackageName() {
			std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
			str name;
			std::getline(cmdline, name, '\0');
			return name;
		}

		void LookUpSensors() {
			if (_sensors.looked) {
				return;
			}
			_sensors.looked = true;
			const str package = PackageName();
			_sensors.manager = ::ASensorManager_getInstanceForPackage(package.c_str());
			if (!_sensors.manager) {
				return;
			}
			_sensors.sensors[0] = ::ASensorManager_getDefaultSensor(_sensors.manager, ASENSOR_TYPE_ACCELEROMETER);
			_sensors.sensors[1] = ::ASensorManager_getDefaultSensor(_sensors.manager, ASENSOR_TYPE_GYROSCOPE);
		}

		void Apply() {
			const bool listening = _sensors.enabled && !_sensors.paused;
			if (listening && !_sensors.queue && _sensors.manager) {
				ALooper* looper = ::ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
				_sensors.queue = ::ASensorManager_createEventQueue(_sensors.manager, looper, SENSOR_LOOPER_IDENT, nullptr, nullptr);
			}
			if (!_sensors.queue) {
				return;
			}
			for (i32 index = 0; index < SENSOR_COUNT; ++index) {
				const ASensor* sensor = _sensors.sensors[index];
				if (!sensor) {
					continue;
				}
				if (listening) {
					::ASensorEventQueue_enableSensor(_sensors.queue, sensor);
					::ASensorEventQueue_setEventRate(_sensors.queue, sensor, SENSOR_PERIOD_MICROSECONDS);
				} else {
					::ASensorEventQueue_disableSensor(_sensors.queue, sensor);
					_sensors.values[index] = {};
				}
			}
		}

		const JavaHooks& Hooks() {
			return GetBridge().GetHooks();
		}

	} // anonymous namespace

	void PollSensors() {
		if (!_sensors.queue || !_sensors.enabled || _sensors.paused) {
			return;
		}
		ASensorEvent events[16];
		ssize_t count = 0;
		while ((count = ::ASensorEventQueue_getEvents(_sensors.queue, events, static_cast<size_t>(std::size(events)))) > 0) {
			for (ssize_t at = 0; at < count; ++at) {
				const ASensorEvent& event = events[at];
				if (event.type == ASENSOR_TYPE_ACCELEROMETER) {
					_sensors.values[0] = Vec3(event.acceleration.x, event.acceleration.y, event.acceleration.z);
				} else if (event.type == ASENSOR_TYPE_GYROSCOPE) {
					_sensors.values[1] = Vec3(event.vector.x, event.vector.y, event.vector.z);
				}
			}
		}
	}

	void SetSensorsPaused(bool paused) {
		if (_sensors.paused == paused) {
			return;
		}
		_sensors.paused = paused;
		Apply();
	}

} // namespace Shalltear::Android

namespace Shalltear::Platform::Services {

	ScreenOrientation GetOrientation(Vec2I windowSizePx) {
		const auto orientation = Android::Hooks().orientation;
		if (!orientation) {
			return windowSizePx.y > windowSizePx.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft;
		}
		return static_cast<ScreenOrientation>(std::clamp(orientation(), 0, static_cast<i32>(ScreenOrientation::LandscapeRight)));
	}

	void SetOrientation(ScreenOrientation orientation) {
		if (const auto set = Android::Hooks().setOrientation) {
			set(static_cast<i32>(orientation));
		}
	}

	void SetKeepAwake(bool keepAwake) {
		if (const auto set = Android::Hooks().setKeepAwake) {
			set(keepAwake);
		}
	}

	bool HasVibrator() {
		const auto has = Android::Hooks().hasVibrator;
		return has && has();
	}

	void Vibrate(f32 seconds, f32 amplitude) {
		if (const auto vibrate = Android::Hooks().vibrate) {
			const i64 milliseconds = std::max<i64>(1, static_cast<i64>(std::lround(seconds * 1000.0f)));
			vibrate(milliseconds, std::clamp(static_cast<i32>(std::lround(amplitude * 255.0f)), 1, 255));
		}
	}

	void CancelVibration() {
		if (const auto cancel = Android::Hooks().cancelVibration) {
			cancel();
		}
	}

	bool HasSensor(Sensor sensor) {
		Android::LookUpSensors();
		return Android::_sensors.sensors[static_cast<i32>(sensor)] != nullptr;
	}

	void SetSensorsEnabled(bool enabled) {
		Android::LookUpSensors();
		Android::_sensors.enabled = enabled;
		Android::Apply();
	}

	Vec3 ReadSensor(Sensor sensor) {
		return Android::_sensors.values[static_cast<i32>(sensor)];
	}

	PermissionStatus GetPermissionStatus(std::string_view name) {
		const auto status = Android::Hooks().permissionStatus;
		if (!status) {
			return PermissionStatus::Denied;
		}
		return static_cast<PermissionStatus>(std::clamp(status(name), 0, static_cast<i32>(PermissionStatus::NotAsked)));
	}

	void RequestPermission(std::string_view name) {
		if (const auto request = Android::Hooks().requestPermission) {
			request(name);
			return;
		}
		PermissionEvents::Answered.Publish(EventBus::GetGlobal(), PermissionAnsweredEvent{str(name), PermissionStatus::Denied});
	}

	bool OpenURL(std::string_view url) {
		const auto open = Android::Hooks().openURL;
		return open && open(url);
	}

	bool ShowErrorDialog(std::string_view title, std::string_view text) {
		const auto show = Android::Hooks().showErrorDialog;
		return show && show(title, text);
	}

} // namespace Shalltear::Platform::Services
