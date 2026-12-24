#pragma once

#include "Shalltear.h"

// moved over island by keyboard/gamepad
class IslandPlayer : public Behavior {
public:
	IslandPlayer();

	SLT_REFLECT_COMPONENT(IslandPlayer, Behavior)
	SLT_REFLECT_FIELD(speed)
	SLT_END_REFLECT()

	f32 speed = 8.0f;

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnUpdate() override;

private:
	InputActionMap _controls;
	ActionId _move;
};
