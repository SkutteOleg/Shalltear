#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "TerrainToolsAPI.h"

#include <functional>
#include <string_view>

namespace Shalltear::TerrainTools {

	inline constexpr u32 CURSOR_RING_SEGMENTS = 96;

	using GroundHeightFn = std::function<bool(f32 x, f32 z, f32& outHeight)>;

	// center's height used where a point has none
	SHALLTEAR_TERRAINTOOLS_API void AppendCursorRing(Vector<DebugLine>& out, const GroundHeightFn& height, const Vec3& center, f32 radius,
													 Color32 color);
	// edges sampled at segments points each
	SHALLTEAR_TERRAINTOOLS_API void AppendGroundRect(Vector<DebugLine>& out, const GroundHeightFn& height, f32 minX, f32 minZ, f32 maxX, f32 maxZ,
													 u32 segments, Color32 color);
	// dimmed above level 0
	SHALLTEAR_TERRAINTOOLS_API Color32 CursorRingColor(Color32 accent, u8 level);
	SHALLTEAR_TERRAINTOOLS_API AABB CursorFrameBounds(const Vec3& point, f32 radius);
	SHALLTEAR_TERRAINTOOLS_API i32 CursorTile(f32 local, f32 tileSize);
	SHALLTEAR_TERRAINTOOLS_API str CursorStatus(const Vec3& point, const Vec3& origin, f32 tileSize, std::string_view layer);

} // namespace Shalltear::TerrainTools
