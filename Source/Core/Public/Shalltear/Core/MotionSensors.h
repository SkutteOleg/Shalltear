#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {

	namespace MotionSensors {

		SHALLTEAR_CORE_API bool HasAccelerometer();
		SHALLTEAR_CORE_API bool HasGyroscope();
		SHALLTEAR_CORE_API void SetEnabled(bool enabled);
		// m/s^2 in device axes (x right, y up, z out of screen)
		SHALLTEAR_CORE_API Vec3 GetAcceleration();
		// rad/s, same axes
		SHALLTEAR_CORE_API Vec3 GetRotationRate();

	} // namespace MotionSensors

} // namespace Shalltear
