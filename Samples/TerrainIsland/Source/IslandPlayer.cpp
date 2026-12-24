#include "IslandPlayer.h"

SLT_REGISTER_TYPE(IslandPlayer)

IslandPlayer::IslandPlayer() {
	_move = _controls.RegisterAction("Move"_hash, ActionType::Axis2D);
	_controls.Bind(_move, {.code = u16(Key::D), .scale = 1.0f, .component = 0});
	_controls.Bind(_move, {.code = u16(Key::A), .scale = -1.0f, .component = 0});
	_controls.Bind(_move, {.code = u16(Key::W), .scale = 1.0f, .component = 1});
	_controls.Bind(_move, {.code = u16(Key::S), .scale = -1.0f, .component = 1});
	_controls.Bind(_move, {.source = InputBinding::Source::GamepadAxis, .code = u16(GamepadAxis::LeftX), .component = 0});
	_controls.Bind(_move, {.source = InputBinding::Source::GamepadAxis, .code = u16(GamepadAxis::LeftY), .component = 1});
}

void IslandPlayer::OnEnable() {
	_controls.Enable();
}

void IslandPlayer::OnDisable() {
	_controls.Disable();
}

void IslandPlayer::OnUpdate() {
	_controls.Evaluate();
	Vec2 input = _controls.GetAxis2D(_move);
	if (input.Length() > 1.0f) {
		input = input.Normalized();
	}
	CharacterController *body = GetOwner()->GetComponent<CharacterController>().Get();
	if (!body) {
		return;
	}
	body->SimpleMove(Vec3{input.x * speed, 0.0f, input.y * speed});
}
