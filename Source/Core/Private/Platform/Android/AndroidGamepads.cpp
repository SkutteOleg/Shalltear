#include "Platform/Android/AndroidInput.h"

#include "Input/InputInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Shalltear::Android {

	namespace {

		// must match WindowsGamepads.cpp
		constexpr f32 LEFT_STICK_DEADZONE = 7849.0f / 32767.0f;
		constexpr f32 RIGHT_STICK_DEADZONE = 8689.0f / 32767.0f;
		constexpr f32 TRIGGER_THRESHOLD = 30.0f / 255.0f;
		constexpr f32 HAT_THRESHOLD = 0.5f;

		struct Pad {
			i32 device = 0;
			bool present = false;
			bool buttons[static_cast<size_t>(GamepadButton::Count)] = {};
			bool keyDpad[4] = {};
			bool digitalTriggers[2] = {};
			f32 axes[RECORD_AXES] = {};
		};

		Pad _pads[Input::MAX_GAMEPADS];

		Pad* Find(i32 device) {
			for (Pad& pad : _pads) {
				if (pad.present && pad.device == device) {
					return &pad;
				}
			}
			return nullptr;
		}

		Pad* Claim(i32 device) {
			if (Pad* known = Find(device)) {
				return known;
			}
			for (Pad& pad : _pads) {
				if (!pad.present) {
					pad = {};
					pad.device = device;
					pad.present = true;
					return &pad;
				}
			}
			return nullptr;
		}

		void PushConnectionEvent(u8 index, bool connected) {
			InputEvent event;
			event.type = connected ? InputEventType::GamepadConnected : InputEventType::GamepadDisconnected;
			event.gamepadIndex = index;
			InputInternal::PushEvent(event);
		}

		void ApplyStickDeadzone(f32 rawX, f32 rawY, f32 deadzone, f32& outX, f32& outY) {
			const f32 magnitude = std::sqrt(rawX * rawX + rawY * rawY);
			if (magnitude <= deadzone) {
				outX = 0.0f;
				outY = 0.0f;
				return;
			}
			const f32 clamped = magnitude > 1.0f ? 1.0f : magnitude;
			const f32 normalized = (clamped - deadzone) / (1.0f - deadzone);
			outX = (rawX / magnitude) * normalized;
			outY = (rawY / magnitude) * normalized;
		}

		f32 ApplyTriggerThreshold(f32 raw) {
			raw = std::clamp(raw, 0.0f, 1.0f);
			return raw <= TRIGGER_THRESHOLD ? 0.0f : (raw - TRIGGER_THRESHOLD) / (1.0f - TRIGGER_THRESHOLD);
		}

		f32 Axis(const Pad& pad, PadAxis axis) {
			return pad.axes[static_cast<size_t>(axis)];
		}

		void Publish(const Pad& pad, GamepadState& out) {
			std::memcpy(out.buttons, pad.buttons, sizeof(out.buttons));
			const f32 hatX = Axis(pad, PadAxis::HatX);
			const f32 hatY = Axis(pad, PadAxis::HatY);
			out.buttons[static_cast<size_t>(GamepadButton::DpadUp)] = pad.keyDpad[0] || hatY < -HAT_THRESHOLD;
			out.buttons[static_cast<size_t>(GamepadButton::DpadDown)] = pad.keyDpad[1] || hatY > HAT_THRESHOLD;
			out.buttons[static_cast<size_t>(GamepadButton::DpadLeft)] = pad.keyDpad[2] || hatX < -HAT_THRESHOLD;
			out.buttons[static_cast<size_t>(GamepadButton::DpadRight)] = pad.keyDpad[3] || hatX > HAT_THRESHOLD;

			f32* axes = out.axes;
			// Android +y is down
			ApplyStickDeadzone(Axis(pad, PadAxis::LeftX), -Axis(pad, PadAxis::LeftY), LEFT_STICK_DEADZONE,
							   axes[static_cast<size_t>(GamepadAxis::LeftX)], axes[static_cast<size_t>(GamepadAxis::LeftY)]);
			ApplyStickDeadzone(Axis(pad, PadAxis::RightX), -Axis(pad, PadAxis::RightY), RIGHT_STICK_DEADZONE,
							   axes[static_cast<size_t>(GamepadAxis::RightX)], axes[static_cast<size_t>(GamepadAxis::RightY)]);
			const f32 left = std::max(Axis(pad, PadAxis::LeftTrigger), pad.digitalTriggers[0] ? 1.0f : 0.0f);
			const f32 right = std::max(Axis(pad, PadAxis::RightTrigger), pad.digitalTriggers[1] ? 1.0f : 0.0f);
			axes[static_cast<size_t>(GamepadAxis::LeftTrigger)] = ApplyTriggerThreshold(left);
			axes[static_cast<size_t>(GamepadAxis::RightTrigger)] = ApplyTriggerThreshold(right);
		}

	} // anonymous namespace

	void ConnectGamepad(i32 device) {
		Claim(device);
	}

	void DisconnectGamepad(i32 device) {
		Pad* pad = Find(device);
		if (!pad) {
			return;
		}
		const u8 slot = static_cast<u8>(pad - _pads);
		*pad = {};
		GamepadState& state = InputInternal::GetState().gamepads[slot];
		if (state.connected) {
			state = {};
			PushConnectionEvent(slot, false);
		}
	}

	void SetGamepadKey(i32 device, i32 keyCode, bool down) {
		Pad* pad = Claim(device);
		if (!pad) {
			return;
		}
		auto set = [pad, down](GamepadButton button) {
			pad->buttons[static_cast<size_t>(button)] = down;
		};
		switch (static_cast<KeyCode>(keyCode)) {
		case KeyCode::ButtonA:
			set(GamepadButton::South);
			break;
		case KeyCode::ButtonB:
			set(GamepadButton::East);
			break;
		case KeyCode::ButtonX:
			set(GamepadButton::West);
			break;
		case KeyCode::ButtonY:
			set(GamepadButton::North);
			break;
		case KeyCode::ButtonL1:
			set(GamepadButton::LeftBumper);
			break;
		case KeyCode::ButtonR1:
			set(GamepadButton::RightBumper);
			break;
		case KeyCode::ButtonL2:
			pad->digitalTriggers[0] = down;
			break;
		case KeyCode::ButtonR2:
			pad->digitalTriggers[1] = down;
			break;
		case KeyCode::ButtonThumbL:
			set(GamepadButton::LeftThumb);
			break;
		case KeyCode::ButtonThumbR:
			set(GamepadButton::RightThumb);
			break;
		case KeyCode::ButtonStart:
			set(GamepadButton::Start);
			break;
		case KeyCode::ButtonSelect:
			set(GamepadButton::Back);
			break;
		case KeyCode::ButtonMode:
			set(GamepadButton::Guide);
			break;
		case KeyCode::DpadUp:
			pad->keyDpad[0] = down;
			break;
		case KeyCode::DpadDown:
			pad->keyDpad[1] = down;
			break;
		case KeyCode::DpadLeft:
			pad->keyDpad[2] = down;
			break;
		case KeyCode::DpadRight:
			pad->keyDpad[3] = down;
			break;
		default:
			break;
		}
	}

	void SetGamepadAxes(i32 device, const f32 (&axes)[RECORD_AXES]) {
		if (Pad* pad = Claim(device)) {
			std::memcpy(pad->axes, axes, sizeof(pad->axes));
		}
	}

	void ForgetGamepads() {
		for (Pad& pad : _pads) {
			pad = {};
		}
	}

} // namespace Shalltear::Android

namespace Shalltear::InputInternal {

	void PollGamepads(bool applicationFocused) {
		State& state = GetState();
		for (u8 i = 0; i < Input::MAX_GAMEPADS; ++i) {
			Android::Pad& pad = Android::_pads[i];
			if (!pad.present) {
				continue;
			}
			GamepadState& out = state.gamepads[i];
			if (!out.connected) {
				out.connected = true;
				Android::PushConnectionEvent(i, true);
			}
			if (applicationFocused) {
				Android::Publish(pad, out);
				continue;
			}
			// no key ups arrive while unfocused (held state dropped)
			const i32 device = pad.device;
			pad = {};
			pad.device = device;
			pad.present = true;
			std::memset(out.buttons, 0, sizeof(out.buttons));
			std::memset(out.axes, 0, sizeof(out.axes));
		}
	}

} // namespace Shalltear::InputInternal
