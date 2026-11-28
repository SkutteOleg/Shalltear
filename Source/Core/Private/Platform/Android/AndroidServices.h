#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::Android {

	void PollSensors();
	void SetSensorsPaused(bool paused);

	struct FrameRateRequest {
		f32 rate = 0.0f;
		i32 result = 0;
		u32 count = 0;
	};

	FrameRateRequest GetFrameRateRequest();

} // namespace Shalltear::Android
