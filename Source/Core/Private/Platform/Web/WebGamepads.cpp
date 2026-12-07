#include "Input/GamepadFilters.h"
#include "Input/InputInternal.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Log.h"

#include <emscripten/emscripten.h>

namespace Shalltear::Web {

	namespace {

		constexpr i32 SNAPSHOT_TRIES = 64;
		constexpr f32 PRESSED = 0.5f;
		// standard mapping indices
		constexpr size_t LEFT_TRIGGER = 6;
		constexpr size_t RIGHT_TRIGGER = 7;

		constinit PadSlots _slots;
		bool _ignoredLogged[PAD_SLOTS] = {};

		constexpr GamepadButton BUTTONS[PAD_BUTTONS] = {
			GamepadButton::South,
			GamepadButton::East,
			GamepadButton::West,
			GamepadButton::North,
			GamepadButton::LeftBumper,
			GamepadButton::RightBumper,
			GamepadButton::Count,
			GamepadButton::Count,
			GamepadButton::Back,
			GamepadButton::Start,
			GamepadButton::LeftThumb,
			GamepadButton::RightThumb,
			GamepadButton::DpadUp,
			GamepadButton::DpadDown,
			GamepadButton::DpadLeft,
			GamepadButton::DpadRight,
			GamepadButton::Guide,
		};

		void PushConnectionEvent(u8 index, bool connected) {
			InputEvent event;
			event.type = connected ? InputEventType::GamepadConnected : InputEventType::GamepadDisconnected;
			event.gamepadIndex = index;
			InputInternal::PushEvent(event);
		}

		void Publish(const PadSnapshot& pad, GamepadState& out) {
			for (size_t i = 0; i < PAD_BUTTONS; ++i) {
				if (BUTTONS[i] != GamepadButton::Count) {
					out.buttons[static_cast<size_t>(BUTTONS[i])] = pad.buttons[i] > PRESSED;
				}
			}
			f32* axes = out.axes;
			// standard mapping's +y is down
			InputInternal::ApplyStickDeadzone(pad.axes[0], -pad.axes[1], InputInternal::LEFT_STICK_DEADZONE, axes[static_cast<size_t>(GamepadAxis::LeftX)],
											  axes[static_cast<size_t>(GamepadAxis::LeftY)]);
			InputInternal::ApplyStickDeadzone(pad.axes[2], -pad.axes[3], InputInternal::RIGHT_STICK_DEADZONE, axes[static_cast<size_t>(GamepadAxis::RightX)],
											  axes[static_cast<size_t>(GamepadAxis::RightY)]);
			axes[static_cast<size_t>(GamepadAxis::LeftTrigger)] = InputInternal::ApplyTriggerThreshold(pad.buttons[LEFT_TRIGGER]);
			axes[static_cast<size_t>(GamepadAxis::RightTrigger)] = InputInternal::ApplyTriggerThreshold(pad.buttons[RIGHT_TRIGGER]);
		}

	} // anonymous namespace

	PadSlots& GetPadSlots() {
		return _slots;
	}

	bool ReadPads(PadSnapshot (&out)[PAD_SLOTS]) {
		for (i32 attempt = 0; attempt < SNAPSHOT_TRIES; ++attempt) {
			const u32 before = _slots.sequence.load(std::memory_order_acquire);
			if ((before & 1u) != 0) {
				continue;
			}
			for (size_t pad = 0; pad < PAD_SLOTS; ++pad) {
				const PadSlots::Slot& slot = _slots.pads[pad];
				PadSnapshot& copy = out[pad];
				copy.connected = slot.connected.load(std::memory_order_relaxed) != 0;
				copy.standard = slot.standard.load(std::memory_order_relaxed) != 0;
				for (size_t i = 0; i < PAD_BUTTONS; ++i) {
					copy.buttons[i] = slot.buttons[i].load(std::memory_order_relaxed);
				}
				for (size_t i = 0; i < PAD_AXES; ++i) {
					copy.axes[i] = slot.axes[i].load(std::memory_order_relaxed);
				}
			}
			std::atomic_thread_fence(std::memory_order_acquire);
			if (_slots.sequence.load(std::memory_order_relaxed) == before) {
				return true;
			}
		}
		return false;
	}

} // namespace Shalltear::Web

namespace Shalltear::InputInternal {

	void PollGamepads(bool applicationFocused) {
		Web::PadSnapshot pads[Web::PAD_SLOTS];
		if (!Web::ReadPads(pads)) {
			return;
		}
		State& state = GetState();
		for (u8 i = 0; i < Web::PAD_SLOTS && i < Input::MAX_GAMEPADS; ++i) {
			const Web::PadSnapshot& pad = pads[i];
			GamepadState& out = state.gamepads[i];
			if (pad.connected && !pad.standard && !Web::_ignoredLogged[i]) {
				Web::_ignoredLogged[i] = true;
				SLT_LOG_INFO("Input", "gamepad {} has no standard mapping in this browser (ignored)", i);
			}
			if (!pad.connected) {
				Web::_ignoredLogged[i] = false;
			}
			const bool usable = pad.connected && pad.standard;
			if (!usable) {
				if (out.connected) {
					out = {};
					Web::PushConnectionEvent(i, false);
				}
				continue;
			}
			if (!out.connected) {
				out.connected = true;
				Web::PushConnectionEvent(i, true);
			}
			if (applicationFocused) {
				Web::Publish(pad, out);
				continue;
			}
			const bool connected = out.connected;
			out = {};
			out.connected = connected;
		}
	}

} // namespace Shalltear::InputInternal

extern "C" EMSCRIPTEN_KEEPALIVE Shalltear::Web::PadSlots* ShalltearWebPadSlots() {
	return &Shalltear::Web::GetPadSlots();
}
