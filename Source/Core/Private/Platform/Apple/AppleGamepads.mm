#include "Input/GamepadFilters.h"
#include "Input/InputInternal.h"

#import <GameController/GameController.h>

#include <cstring>

namespace Shalltear::InputInternal {

	namespace {

		struct Backend {
			__strong GCController* slots[Input::MAX_GAMEPADS] = {};
		};

		Backend& GetBackend() {
			static Backend backend;
			return backend;
		}

		void PushConnectionEvent(u8 index, bool connected) {
			InputEvent event;
			event.type = connected ? InputEventType::GamepadConnected : InputEventType::GamepadDisconnected;
			event.gamepadIndex = index;
			PushEvent(event);
		}

		void Publish(GCExtendedGamepad* pad, GamepadState& out) {
			out.connected = true;
			auto set = [&out](GamepadButton button, bool pressed) {
				out.buttons[static_cast<size_t>(button)] = pressed;
			};

			set(GamepadButton::South, pad.buttonA.pressed);
			set(GamepadButton::East, pad.buttonB.pressed);
			set(GamepadButton::West, pad.buttonX.pressed);
			set(GamepadButton::North, pad.buttonY.pressed);
			set(GamepadButton::LeftBumper, pad.leftShoulder.pressed);
			set(GamepadButton::RightBumper, pad.rightShoulder.pressed);
			set(GamepadButton::Back, pad.buttonOptions ? pad.buttonOptions.pressed : false);
			set(GamepadButton::Start, pad.buttonMenu.pressed);
			set(GamepadButton::Guide, pad.buttonHome ? pad.buttonHome.pressed : false);
			set(GamepadButton::LeftThumb, pad.leftThumbstickButton ? pad.leftThumbstickButton.pressed : false);
			set(GamepadButton::RightThumb, pad.rightThumbstickButton ? pad.rightThumbstickButton.pressed : false);
			set(GamepadButton::DpadUp, pad.dpad.up.pressed);
			set(GamepadButton::DpadDown, pad.dpad.down.pressed);
			set(GamepadButton::DpadLeft, pad.dpad.left.pressed);
			set(GamepadButton::DpadRight, pad.dpad.right.pressed);

			f32* axes = out.axes;
			ApplyStickDeadzone(pad.leftThumbstick.xAxis.value, pad.leftThumbstick.yAxis.value,
							   LEFT_STICK_DEADZONE,
							   axes[static_cast<size_t>(GamepadAxis::LeftX)], axes[static_cast<size_t>(GamepadAxis::LeftY)]);
			ApplyStickDeadzone(pad.rightThumbstick.xAxis.value, pad.rightThumbstick.yAxis.value,
							   RIGHT_STICK_DEADZONE,
							   axes[static_cast<size_t>(GamepadAxis::RightX)], axes[static_cast<size_t>(GamepadAxis::RightY)]);
			axes[static_cast<size_t>(GamepadAxis::LeftTrigger)] = ApplyTriggerThreshold(pad.leftTrigger.value);
			axes[static_cast<size_t>(GamepadAxis::RightTrigger)] = ApplyTriggerThreshold(pad.rightTrigger.value);
		}

	} // anonymous namespace

	void PollGamepads(bool applicationFocused) {
		@autoreleasepool {
			Backend& backend = GetBackend();
			State& state = GetState();
			NSArray<GCController*>* connected = [GCController controllers];

			for (u8 i = 0; i < Input::MAX_GAMEPADS; ++i) {
				if (backend.slots[i] && ![connected containsObject:backend.slots[i]]) {
					backend.slots[i] = nil;
					if (state.gamepads[i].connected) {
						state.gamepads[i] = {};
						PushConnectionEvent(i, false);
					}
				}
			}

			for (GCController* controller in connected) {
				if (!controller.extendedGamepad) {
					continue;
				}
				bool assigned = false;
				for (u8 i = 0; i < Input::MAX_GAMEPADS; ++i) {
					if (backend.slots[i] == controller) {
						assigned = true;
						break;
					}
				}
				if (assigned) {
					continue;
				}
				for (u8 i = 0; i < Input::MAX_GAMEPADS; ++i) {
					if (!backend.slots[i]) {
						backend.slots[i] = controller;
						state.gamepads[i] = {};
						state.gamepads[i].connected = true;
						PushConnectionEvent(i, true);
						break;
					}
				}
			}

			for (u8 i = 0; i < Input::MAX_GAMEPADS; ++i) {
				GCController* controller = backend.slots[i];
				if (!controller) {
					continue;
				}
				GamepadState& out = state.gamepads[i];
				if (applicationFocused && controller.extendedGamepad) {
					Publish(controller.extendedGamepad, out);
				} else {
					std::memset(out.buttons, 0, sizeof(out.buttons));
					std::memset(out.axes, 0, sizeof(out.axes));
				}
			}
		}
	}

} // namespace Shalltear::InputInternal
