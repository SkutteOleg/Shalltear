#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Haptics.h"
#include "Shalltear/Core/MotionSensors.h"
#include "Shalltear/Core/Permissions.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Window/Window.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include "Platform/Services.h"

#include <algorithm>

namespace Shalltear {

	namespace {

		bool _sensorsEnabled = false;

		Vec2I PrimaryWindowSize() {
			const Window* window = WindowSystem::GetPrimaryWindow().Get();
			return window ? window->GetClientSize() : Vec2I{};
		}

	} // anonymous namespace

	namespace Platform::Services {

		namespace {

			Insets _insets;

		} // anonymous namespace

		void PostInsets(const Insets& insets) {
			_insets = insets;
		}

		Insets GetInsets() {
			return _insets;
		}

	} // namespace Platform::Services

	namespace Screen {

		RectI GetSafeArea() {
			const Vec2I size = PrimaryWindowSize();
			const Platform::Services::Insets insets = Platform::Services::GetInsets();
			const i32 left = std::clamp(insets.left, 0, size.x);
			const i32 top = std::clamp(insets.top, 0, size.y);
			const i32 right = std::clamp(insets.right, 0, size.x - left);
			const i32 bottom = std::clamp(insets.bottom, 0, size.y - top);
			return RectI(left, top, size.x - left - right, size.y - top - bottom);
		}

		ScreenOrientation GetOrientation() {
			return Platform::Services::GetOrientation(PrimaryWindowSize());
		}

		void SetOrientation(ScreenOrientation orientation) {
			Platform::Services::SetOrientation(orientation);
		}

		void SetKeepAwake(bool keepAwake) {
			Platform::Services::SetKeepAwake(keepAwake);
		}

	} // namespace Screen

	namespace Haptics {

		bool IsAvailable() {
			return Platform::Services::HasVibrator();
		}

		void Vibrate(f32 seconds, f32 amplitude) {
			if (seconds > 0.0f && amplitude > 0.0f) {
				Platform::Services::Vibrate(seconds, std::min(amplitude, 1.0f));
			}
		}

		void Cancel() {
			Platform::Services::CancelVibration();
		}

	} // namespace Haptics

	namespace MotionSensors {

		bool HasAccelerometer() {
			return Platform::Services::HasSensor(Platform::Services::Sensor::Accelerometer);
		}

		bool HasGyroscope() {
			return Platform::Services::HasSensor(Platform::Services::Sensor::Gyroscope);
		}

		void SetEnabled(bool enabled) {
			if (_sensorsEnabled == enabled) {
				return;
			}
			_sensorsEnabled = enabled;
			Platform::Services::SetSensorsEnabled(enabled);
		}

		Vec3 GetAcceleration() {
			return _sensorsEnabled ? Platform::Services::ReadSensor(Platform::Services::Sensor::Accelerometer) : Vec3{};
		}

		Vec3 GetRotationRate() {
			return _sensorsEnabled ? Platform::Services::ReadSensor(Platform::Services::Sensor::Gyroscope) : Vec3{};
		}

	} // namespace MotionSensors

	namespace Permissions {

		PermissionStatus GetStatus(std::string_view name) {
			return name.empty() ? PermissionStatus::Denied : Platform::Services::GetPermissionStatus(name);
		}

		void Request(std::string_view name) {
			if (name.empty()) {
				PermissionEvents::Answered.Publish(EventBus::GetGlobal(), PermissionAnsweredEvent{str(name), PermissionStatus::Denied});
				return;
			}
			Platform::Services::RequestPermission(name);
		}

	} // namespace Permissions

	bool Application::OpenURL(std::string_view url) {
		return !url.empty() && Platform::Services::OpenURL(url);
	}

	bool Application::ShowErrorDialog(std::string_view title, std::string_view text) {
		if (text.empty()) {
			return false;
		}
		// locked mouse can't reach dialog
		const Handle<Window> focused = WindowSystem::GetFocusedWindow();
		const CursorMode mode = focused.IsValid() ? focused->GetCursorMode() : CursorMode::Normal;
		if (focused.IsValid()) {
			focused->SetCursorMode(CursorMode::Normal);
		}
		const bool shown = Platform::Services::ShowErrorDialog(title, text);
		if (focused.IsValid()) {
			focused->SetCursorMode(mode);
		}
		return shown;
	}

} // namespace Shalltear
