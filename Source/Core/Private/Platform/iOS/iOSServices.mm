#include "Platform/Services.h"

#include "Platform/iOS/iOSBridge.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Log.h"

#import <CoreHaptics/CoreHaptics.h>
#import <CoreMotion/CoreMotion.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <os/signpost.h>

namespace Shalltear::Platform::Services {

	namespace {

		constexpr f32 STANDARD_GRAVITY = 9.80665f;
		constexpr NSTimeInterval SENSOR_INTERVAL_SECONDS = 1.0 / 60.0;

		struct MotionState {
			__strong CMMotionManager* manager = nil;
			bool enabled = false;
		};

		struct HapticState {
			__strong CHHapticEngine* engine = nil;
			__strong id<CHHapticPatternPlayer> player = nil;
			bool checked = false;
			bool supported = false;
		};

		MotionState& Motion() {
			static MotionState state;
			return state;
		}

		HapticState& Haptics() {
			static HapticState state;
			return state;
		}

		CMMotionManager* EnsureMotionManager() {
			MotionState& state = Motion();
			if (!state.manager) {
				state.manager = [[CMMotionManager alloc] init];
			}
			return state.manager;
		}

		os_log_t TraceLog() {
			static os_log_t log = os_log_create("dev.shalltear.engine", OS_LOG_CATEGORY_POINTS_OF_INTEREST);
			return log;
		}

		struct ActiveSignpost {
			os_signpost_id_t id = OS_SIGNPOST_ID_INVALID;
		};

		std::vector<ActiveSignpost>& TraceStack() {
			static thread_local std::vector<ActiveSignpost> stack;
			return stack;
		}

	} // anonymous namespace

	ScreenOrientation GetOrientation(Vec2I windowSizePx) {
		return iOS::GetCurrentOrientation(windowSizePx);
	}

	void SetOrientation(ScreenOrientation orientation) {
		iOS::SetPreferredOrientation(orientation);
	}

	void SetKeepAwake(bool keepAwake) {
		@autoreleasepool {
			if (iOS::IsApplicationRunning()) {
				[UIApplication sharedApplication].idleTimerDisabled = keepAwake ? YES : NO;
			}
		}
	}

	bool HasVibrator() {
		@autoreleasepool {
			HapticState& state = Haptics();
			if (!state.checked) {
				state.checked = true;
				state.supported = [CHHapticEngine capabilitiesForHardware].supportsHaptics == YES;
			}
			return state.supported;
		}
	}

	void Vibrate(f32 seconds, f32 amplitude) {
		@autoreleasepool {
			if (!HasVibrator()) {
				return;
			}
			const f32 clampedDuration = std::clamp(seconds, 0.001f, 30.0f);
			const f32 clampedIntensity = std::clamp(amplitude, 0.0f, 1.0f);
			HapticState& state = Haptics();
			NSError* error = nil;
			if (!state.engine) {
				state.engine = [[CHHapticEngine alloc] initAndReturnError:&error];
				if (error || !state.engine) {
					return;
				}
			}
			if (![state.engine startAndReturnError:&error]) {
				return;
			}
			CHHapticEventParameter* intensity =
				[[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity
															  value:clampedIntensity];
			CHHapticEventParameter* sharpness =
				[[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticSharpness
															  value:0.5f];
			CHHapticEvent* event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
																 parameters:@[ intensity, sharpness ]
															   relativeTime:0.0
																   duration:static_cast<NSTimeInterval>(clampedDuration)];
			CHHapticPattern* pattern = [[CHHapticPattern alloc] initWithEvents:@[ event ] parameters:@[] error:&error];
			if (error || !pattern) {
				return;
			}
			state.player = [state.engine createPlayerWithPattern:pattern error:&error];
			if (!error && state.player) {
				[state.player startAtTime:CHHapticTimeImmediate error:&error];
			}
		}
	}

	void CancelVibration() {
		@autoreleasepool {
			HapticState& state = Haptics();
			if (state.player) {
				[state.player stopAtTime:CHHapticTimeImmediate error:nil];
				state.player = nil;
			}
		}
	}

	bool HasSensor(Sensor sensor) {
		@autoreleasepool {
			CMMotionManager* manager = EnsureMotionManager();
			if (!manager) {
				return false;
			}
			return sensor == Sensor::Accelerometer ? manager.accelerometerAvailable == YES : manager.gyroAvailable == YES;
		}
	}

	void SetSensorsEnabled(bool enabled) {
		@autoreleasepool {
			MotionState& state = Motion();
			if (state.enabled == enabled) {
				return;
			}
			state.enabled = enabled;
			CMMotionManager* manager = EnsureMotionManager();
			if (!manager) {
				return;
			}
			if (enabled) {
				if (manager.accelerometerAvailable) {
					manager.accelerometerUpdateInterval = SENSOR_INTERVAL_SECONDS;
					[manager startAccelerometerUpdates];
				}
				if (manager.gyroAvailable) {
					manager.gyroUpdateInterval = SENSOR_INTERVAL_SECONDS;
					[manager startGyroUpdates];
				}
			} else {
				if (manager.accelerometerActive) {
					[manager stopAccelerometerUpdates];
				}
				if (manager.gyroActive) {
					[manager stopGyroUpdates];
				}
			}
		}
	}

	Vec3 ReadSensor(Sensor sensor) {
		@autoreleasepool {
			MotionState& state = Motion();
			if (!state.enabled || !state.manager) {
				return {};
			}
			if (sensor == Sensor::Accelerometer) {
				CMAccelerometerData* data = state.manager.accelerometerData;
				if (!data) {
					return {};
				}
				return Vec3(static_cast<f32>(data.acceleration.x) * STANDARD_GRAVITY,
							static_cast<f32>(data.acceleration.y) * STANDARD_GRAVITY,
							static_cast<f32>(data.acceleration.z) * STANDARD_GRAVITY);
			}
			CMGyroData* data = state.manager.gyroData;
			if (!data) {
				return {};
			}
			return Vec3(static_cast<f32>(data.rotationRate.x),
						static_cast<f32>(data.rotationRate.y),
						static_cast<f32>(data.rotationRate.z));
		}
	}

	PermissionStatus GetPermissionStatus(std::string_view) {
		return PermissionStatus::Granted;
	}

	void RequestPermission(std::string_view name) {
		PermissionEvents::Answered.Publish(EventBus::GetGlobal(), PermissionAnsweredEvent{str(name), PermissionStatus::Granted});
	}

	void ReportFrameWork(f64, f64) {
	}

	bool IsSystemTracing() {
		return os_signpost_enabled(TraceLog());
	}

	void BeginTraceSection(const char* name) {
		os_log_t log = TraceLog();
		if (!os_signpost_enabled(log)) {
			return;
		}
		const os_signpost_id_t id = os_signpost_id_generate(log);
		TraceStack().push_back({id});
		os_signpost_interval_begin(log, id, "ShalltearSection", "%{public}s", name ? name : "");
	}

	void EndTraceSection() {
		std::vector<ActiveSignpost>& stack = TraceStack();
		if (stack.empty()) {
			return;
		}
		const os_signpost_id_t id = stack.back().id;
		stack.pop_back();
		os_log_t log = TraceLog();
		if (os_signpost_enabled(log)) {
			os_signpost_interval_end(log, id, "ShalltearSection");
		}
	}

} // namespace Shalltear::Platform::Services
