#pragma once

#include "Shalltear/Core/Types.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::InputInternal {

	// must match WindowsGamepads.cpp
	inline constexpr f32 LEFT_STICK_DEADZONE = 7849.0f / 32767.0f;
	inline constexpr f32 RIGHT_STICK_DEADZONE = 8689.0f / 32767.0f;
	inline constexpr f32 TRIGGER_THRESHOLD = 30.0f / 255.0f;

	inline void ApplyStickDeadzone(f32 rawX, f32 rawY, f32 deadzone, f32& outX, f32& outY) {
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

	inline f32 ApplyTriggerThreshold(f32 raw) {
		raw = std::clamp(raw, 0.0f, 1.0f);
		return raw <= TRIGGER_THRESHOLD ? 0.0f : (raw - TRIGGER_THRESHOLD) / (1.0f - TRIGGER_THRESHOLD);
	}

} // namespace Shalltear::InputInternal
