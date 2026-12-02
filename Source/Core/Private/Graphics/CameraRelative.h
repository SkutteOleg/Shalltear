#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Vector.h"

namespace Shalltear::GraphicsInternal {

	SHALLTEAR_CORE_API Vec4 ViewPositionOf(const Mat4& view, const Vec3& point);

	SHALLTEAR_CORE_API Vec4 ClipPositionOf(const Mat4& view, const Mat4& projection, const Vec3& point);

	// applied to position minus origin (w = 1)
	SHALLTEAR_CORE_API Mat4 RelativeViewProjection(const Mat4& view, const Mat4& projection, const Vec3& origin);

} // namespace Shalltear::GraphicsInternal
