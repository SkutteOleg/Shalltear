#include "Platform/Services.h"

#include "Shalltear/Core/Event.h"

namespace Shalltear::Platform::Services {

	ScreenOrientation GetOrientation(Vec2I windowSizePx) {
		return windowSizePx.y > windowSizePx.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft;
	}

	void SetOrientation(ScreenOrientation) {
	}

	void SetKeepAwake(bool) {
	}

	bool HasVibrator() {
		return false;
	}

	void Vibrate(f32, f32) {
	}

	void CancelVibration() {
	}

	bool HasSensor(Sensor) {
		return false;
	}

	void SetSensorsEnabled(bool) {
	}

	Vec3 ReadSensor(Sensor) {
		return {};
	}

	PermissionStatus GetPermissionStatus(std::string_view) {
		return PermissionStatus::Granted;
	}

	void RequestPermission(std::string_view name) {
		PermissionEvents::Answered.Publish(EventBus::GetGlobal(), PermissionAnsweredEvent{str(name), PermissionStatus::Granted});
	}

	bool OpenURL(std::string_view) {
		return false;
	}

	void ReportFrameWork(f64, f64) {
	}

	bool IsSystemTracing() {
		return false;
	}

	void BeginTraceSection(const char*) {
	}

	void EndTraceSection() {
	}

} // namespace Shalltear::Platform::Services
