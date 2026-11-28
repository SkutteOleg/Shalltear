#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"

namespace Shalltear {
	class Window;
} // namespace Shalltear

namespace Shalltear::GraphicsInternal {

	SHALLTEAR_CORE_API bool HasWindowSwapChain(Handle<Window> window);
	// test hook, applied by window's next chain rebuild
	SHALLTEAR_CORE_API void SimulateWindowRotation(Handle<Window> window, RHI::SurfaceRotation rotation);

	inline bool IsQuarterTurn(RHI::SurfaceRotation rotation) {
		return rotation == RHI::SurfaceRotation::Rotate90 || rotation == RHI::SurfaceRotation::Rotate270;
	}

	inline Vec2I TurnSize(Vec2I uprightPx, RHI::SurfaceRotation rotation) {
		return IsQuarterTurn(rotation) ? Vec2I{uprightPx.y, uprightPx.x} : uprightPx;
	}

	// upright pixel -> pixel of the image turned clockwise by rotation
	inline Vec2I TurnPoint(Vec2I pointPx, Vec2I uprightPx, RHI::SurfaceRotation rotation) {
		switch (rotation) {
		case RHI::SurfaceRotation::Rotate90:
			return {uprightPx.y - 1 - pointPx.y, pointPx.x};
		case RHI::SurfaceRotation::Rotate180:
			return {uprightPx.x - 1 - pointPx.x, uprightPx.y - 1 - pointPx.y};
		case RHI::SurfaceRotation::Rotate270:
			return {pointPx.y, uprightPx.x - 1 - pointPx.x};
		default:
			return pointPx;
		}
	}

	inline RectI TurnRect(RectI rect, Vec2I uprightPx, RHI::SurfaceRotation rotation) {
		switch (rotation) {
		case RHI::SurfaceRotation::Rotate90:
			return {uprightPx.y - rect.position.y - rect.size.y, rect.position.x, rect.size.y, rect.size.x};
		case RHI::SurfaceRotation::Rotate180:
			return {uprightPx.x - rect.position.x - rect.size.x, uprightPx.y - rect.position.y - rect.size.y, rect.size.x, rect.size.y};
		case RHI::SurfaceRotation::Rotate270:
			return {rect.position.y, uprightPx.x - rect.position.x - rect.size.x, rect.size.y, rect.size.x};
		default:
			return rect;
		}
	}

} // namespace Shalltear::GraphicsInternal
