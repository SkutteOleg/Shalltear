#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {

	namespace Haptics {

		SHALLTEAR_CORE_API bool IsAvailable();
		// amplitude 0-1
		SHALLTEAR_CORE_API void Vibrate(f32 seconds, f32 amplitude);
		SHALLTEAR_CORE_API void Cancel();

	} // namespace Haptics

} // namespace Shalltear
