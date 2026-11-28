#include "InputBindings.h"

namespace Shalltear::CSharpImpl::InputBindings {

	// must match Input.cs
	static_assert(Input::MAX_GAMEPADS == 4);
	static_assert(static_cast<u32>(GamepadButton::Count) <= 32);
	static_assert(static_cast<u32>(GamepadAxis::Count) == 6);

	bool IsKeyDown(Key key) noexcept {
		return Input::IsKeyDown(key);
	}

	bool WasKeyPressed(Key key) noexcept {
		return Input::WasKeyPressed(key);
	}

	bool WasKeyReleased(Key key) noexcept {
		return Input::WasKeyReleased(key);
	}

	KeyMod GetKeyMods() noexcept {
		return Input::GetKeyMods();
	}

	bool IsMouseButtonDown(MouseButton button) noexcept {
		return Input::IsMouseButtonDown(button);
	}

	bool WasMouseButtonPressed(MouseButton button) noexcept {
		return Input::WasMouseButtonPressed(button);
	}

	bool WasMouseButtonReleased(MouseButton button) noexcept {
		return Input::WasMouseButtonReleased(button);
	}

	Vec2I GetMousePosition() noexcept {
		return Input::GetMousePosition();
	}

	Vec2 GetMouseDelta() noexcept {
		return Input::GetMouseDelta();
	}

	Vec2 GetMouseWheel() noexcept {
		return Input::GetMouseWheel();
	}

	bool HasTouchScreen() noexcept {
		return Input::HasTouchScreen();
	}

	bool GetTouchPointerEmulation() noexcept {
		return Input::GetTouchPointerEmulation();
	}

	void FillGamepad(i32 index, std::span<SltGamepadState> state) noexcept {
		if (state.empty()) {
			return;
		}
		SltGamepadState& out = state[0];
		out = {};
		if (index < 0 || index >= Input::MAX_GAMEPADS) {
			return;
		}
		const GamepadState& pad = Input::GetGamepad(static_cast<u8>(index));
		out.connected = pad.connected ? 1 : 0;
		for (u32 button = 0; button < static_cast<u32>(GamepadButton::Count); ++button) {
			out.buttons |= pad.buttons[button] ? 1u << button : 0u;
		}
		out.leftX = pad.GetAxis(GamepadAxis::LeftX);
		out.leftY = pad.GetAxis(GamepadAxis::LeftY);
		out.rightX = pad.GetAxis(GamepadAxis::RightX);
		out.rightY = pad.GetAxis(GamepadAxis::RightY);
		out.leftTrigger = pad.GetAxis(GamepadAxis::LeftTrigger);
		out.rightTrigger = pad.GetAxis(GamepadAxis::RightTrigger);
	}

	i32 FillFrameEvents(std::span<SltInputEvent> events) noexcept {
		i32 count = 0;
		for (const InputEvent& event : Input::GetFrameEvents()) {
			if (static_cast<size_t>(count) < events.size()) {
				SltInputEvent& out = events[static_cast<size_t>(count)];
				out = {};
				out.type = static_cast<uint8_t>(event.type);
				out.mods = static_cast<uint8_t>(event.mods);
				out.button = static_cast<uint8_t>(event.button);
				out.repeat = event.repeat ? 1 : 0;
				out.key = static_cast<uint16_t>(event.key);
				out.scancode = event.scancode;
				out.gamepadIndex = event.gamepadIndex;
				out.mousePosPx = event.mousePosPx;
				out.wheel = event.wheel;
				out.codepoint = static_cast<uint32_t>(event.codepoint);
				out.touchId = event.touchId;
				out.pressure = event.pressure;
			}
			++count;
		}
		return count;
	}

	i32 FillTouches(std::span<SltTouch> touches) noexcept {
		const std::span<const Touch> live = Input::GetTouches();
		for (size_t i = 0; i < live.size() && i < touches.size(); ++i) {
			SltTouch& out = touches[i];
			out = {};
			out.id = live[i].id;
			out.positionPx = live[i].positionPx;
			out.deltaPx = live[i].deltaPx;
			out.pressure = live[i].pressure;
			out.phase = static_cast<uint8_t>(live[i].phase);
		}
		return static_cast<i32>(live.size());
	}

} // namespace Shalltear::CSharpImpl::InputBindings
