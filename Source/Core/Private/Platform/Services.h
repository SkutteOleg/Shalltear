#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Permissions.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Types.h"

#include <string_view>

namespace Shalltear::Platform::Services {

	enum class Sensor : u8 {
		Accelerometer = 0,
		Gyroscope
	};

	struct Insets {
		i32 left = 0;
		i32 top = 0;
		i32 right = 0;
		i32 bottom = 0;
	};

	// window pixels, from platform layer or a test
	SHALLTEAR_CORE_API void PostInsets(const Insets& insets);
	SHALLTEAR_CORE_API Insets GetInsets();

	ScreenOrientation GetOrientation(Vec2I windowSizePx);
	void SetOrientation(ScreenOrientation orientation);
	void SetKeepAwake(bool keepAwake);

	bool HasVibrator();
	void Vibrate(f32 seconds, f32 amplitude);
	void CancelVibration();

	bool HasSensor(Sensor sensor);
	void SetSensorsEnabled(bool enabled);
	Vec3 ReadSensor(Sensor sensor);

	PermissionStatus GetPermissionStatus(std::string_view name);
	void RequestPermission(std::string_view name);

	bool OpenURL(std::string_view url);
	bool ShowErrorDialog(std::string_view title, std::string_view text);

	void ReportFrameWork(f64 workSeconds, f64 targetSeconds);

	bool IsSystemTracing();
	void BeginTraceSection(const char* name);
	void EndTraceSection();

} // namespace Shalltear::Platform::Services
