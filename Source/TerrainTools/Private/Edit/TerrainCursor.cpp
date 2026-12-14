#include "Edit/TerrainCursor.h"

#include "Shalltear/Core/Math/MathUtil.h"

#include <cmath>
#include <format>

namespace Shalltear::TerrainTools {

	void AppendCursorRing(Vector<DebugLine>& out, const GroundHeightFn& height, const Vec3& center, f32 radius, Color32 color) {
		if (!(radius > 0.0f) || !std::isfinite(radius)) {
			return;
		}
		auto pointAt = [&](u32 index) {
			const f32 angle = Math::TAU * static_cast<f32>(index) / static_cast<f32>(CURSOR_RING_SEGMENTS);
			Vec3 point(center.x + radius * std::cos(angle), center.y, center.z + radius * std::sin(angle));
			f32 ground = 0.0f;
			if (height && height(point.x, point.z, ground)) {
				point.y = ground;
			}
			return point;
		};
		const Vec3 first = pointAt(0);
		Vec3 previous = first;
		for (u32 index = 1; index <= CURSOR_RING_SEGMENTS; ++index) {
			const Vec3 next = index == CURSOR_RING_SEGMENTS ? first : pointAt(index);
			out.push_back(DebugLine{previous, next, color});
			previous = next;
		}
	}

	void AppendGroundRect(Vector<DebugLine>& out, const GroundHeightFn& height, f32 minX, f32 minZ, f32 maxX, f32 maxZ, u32 segments, Color32 color) {
		const Vec2 corners[5] = {{minX, minZ}, {maxX, minZ}, {maxX, maxZ}, {minX, maxZ}, {minX, minZ}};
		const u32 steps = std::max(segments, 1u);
		for (u32 edge = 0; edge < 4; ++edge) {
			Vec3 previous;
			for (u32 step = 0; step <= steps; ++step) {
				const f32 t = static_cast<f32>(step) / static_cast<f32>(steps);
				const Vec2 at = corners[edge] + (corners[edge + 1] - corners[edge]) * t;
				f32 y = 0.0f;
				if (!height(at.x, at.y, y)) {
					y = previous.y;
				}
				const Vec3 point(at.x, y, at.y);
				if (step > 0) {
					out.push_back(DebugLine{previous, point, color});
				}
				previous = point;
			}
		}
	}

	Color32 CursorRingColor(Color32 accent, u8 level) {
		if (level == 0) {
			return accent;
		}
		Color32 dimmed = accent;
		dimmed.a = static_cast<u8>(accent.a * 35u / 100u);
		return dimmed;
	}

	AABB CursorFrameBounds(const Vec3& point, f32 radius) {
		const f32 reach = radius > 0.0f && std::isfinite(radius) ? radius : 1.0f;
		return AABB(point - Vec3(reach, reach, reach), point + Vec3(reach, reach, reach));
	}

	i32 CursorTile(f32 local, f32 tileSize) {
		return tileSize > 0.0f ? static_cast<i32>(std::floor(local / tileSize)) : 0;
	}

	str CursorStatus(const Vec3& point, const Vec3& origin, f32 tileSize, std::string_view layer) {
		const i32 tileX = CursorTile(point.x - origin.x, tileSize);
		const i32 tileZ = CursorTile(point.z - origin.z, tileSize);
		str text = std::format("{:.1f}, {:.1f} m  height {:.2f} m  tile {}, {}", point.x, point.z, point.y, tileX, tileZ);
		if (!layer.empty()) {
			text += "  ";
			text += layer;
		}
		return text;
	}

} // namespace Shalltear::TerrainTools
