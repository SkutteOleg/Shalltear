#include "ShadowCasterCulling.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Shalltear::GraphicsInternal {

	namespace {

		bool IsFinite(const Vec3& v) {
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		Vec2 ClipDepthRange(const Mat4& projection) {
			const f32 infinity = std::numeric_limits<f32>::infinity();
			const f32 atZero = -projection(2, 3) / projection(2, 2);
			const f32 atOne = (projection(3, 3) - projection(2, 3)) / (projection(2, 2) - projection(3, 2));
			const bool zeroFinite = std::isfinite(atZero);
			const bool oneFinite = std::isfinite(atOne);
			if (zeroFinite && oneFinite) {
				return Vec2(std::min(atZero, atOne), std::max(atZero, atOne));
			}
			if (zeroFinite || oneFinite) {
				return Vec2(zeroFinite ? atZero : atOne, infinity);
			}
			return Vec2(-infinity, infinity);
		}

		bool IntersectPlanes(const Plane& a, const Plane& b, const Plane& c, Vec3& out) {
			const Vec3 bc = Vec3::Cross(b.normal, c.normal);
			const f32 determinant = Vec3::Dot(a.normal, bc);
			if (!(std::abs(determinant) > 1e-6f)) {
				return false;
			}
			out = (bc * -a.distance + Vec3::Cross(c.normal, a.normal) * -b.distance +
				   Vec3::Cross(a.normal, b.normal) * -c.distance) /
				  determinant;
			return IsFinite(out);
		}

		// face = axis * 2 + side, corner bit k = side on axis k
		bool ReceiverCorners(const Mat4& view, const Mat4& projection, Vec2 depths, Plane (&faces)[6], Vec3 (&corners)[8]) {
			const Frustum camera = Frustum::FromMatrix(projection * view);
			const Vec3 forward(view(2, 0), view(2, 1), view(2, 2));
			faces[0] = camera.planes[Frustum::Left];
			faces[1] = camera.planes[Frustum::Right];
			faces[2] = camera.planes[Frustum::Bottom];
			faces[3] = camera.planes[Frustum::Top];
			faces[4] = Plane(forward, view(2, 3) - depths.x).Normalized();
			faces[5] = Plane(-forward, depths.y - view(2, 3)).Normalized();
			for (u32 corner = 0; corner < 8; ++corner) {
				if (!IntersectPlanes(faces[corner & 1u], faces[2 + ((corner >> 1) & 1u)], faces[4 + (corner >> 2)], corners[corner])) {
					return false;
				}
			}
			return true;
		}

		Vec2 ClipReceiverDepths(const Mat4& projection, Vec2 receiverDepths) {
			const Vec2 clip = ClipDepthRange(projection);
			return Vec2(std::max(receiverDepths.x, clip.x), std::min(receiverDepths.y, clip.y));
		}

		bool IsOblique(const Mat4& projection) {
			return projection(2, 0) != 0.0f || projection(2, 1) != 0.0f;
		}

	} // namespace

	f32 ShadowFilterReachTexels(u32 pcfTaps) {
		return static_cast<f32>(std::max(pcfTaps, 1u) + 1) * 0.5f + 1.0f;
	}

	f32 ShadowReceiverMarginTexels(u32 pcfTaps, f32 normalBias) {
		return ShadowFilterReachTexels(pcfTaps) * std::sqrt(2.0f) + std::abs(normalBias) + 1.0f;
	}

	f32 ShadowReceiverMargin(u32 pcfTaps, f32 texelSize, f32 normalBias, f32 normalOffset) {
		return texelSize * ShadowReceiverMarginTexels(pcfTaps, normalBias) + std::abs(normalOffset);
	}

	CullVolume BuildCasterVolume(const Mat4& view, const Mat4& projection, Vec2 receiverDepths, const Vec4& light, f32 margin) {
		const Vec2 depths = ClipReceiverDepths(projection, receiverDepths);
		if (!std::isfinite(depths.x) || !std::isfinite(depths.y) || !std::isfinite(margin)) {
			return CullVolume{};
		}
		CullVolume volume;
		if (depths.x >= depths.y) {
			volume.planes[0] = Plane(Vec3::Zero(), -1.0f);
			volume.planeCount = 1;
			return volume;
		}

		Plane faces[6];
		Vec3 corners[8];
		if (!ReceiverCorners(view, projection, depths, faces, corners)) {
			return CullVolume{};
		}

		auto add = [&volume, margin](const Plane& plane) {
			volume.planes[volume.planeCount++] = Plane(plane.normal, plane.distance + margin);
		};
		const Vec3 lightPoint = light.XYZ();
		bool kept[6];
		for (u32 face = 0; face < 6; ++face) {
			kept[face] = Vec3::Dot(faces[face].normal, lightPoint) + faces[face].distance * light.w >= 0.0f;
			if (kept[face]) {
				add(faces[face]);
			}
		}
		for (u32 a = 0; a < 6; ++a) {
			for (u32 b = a + 1; b < 6; ++b) {
				const u32 axisA = a / 2;
				const u32 axisB = b / 2;
				if (axisA == axisB || kept[a] == kept[b]) {
					continue;
				}
				const u32 first = ((a & 1u) << axisA) | ((b & 1u) << axisB);
				const Vec3& p0 = corners[first];
				const Vec3& p1 = corners[first | (1u << (3 - axisA - axisB))];
				const Vec3 edge = p1 - p0;
				const Vec3 toLight = lightPoint - p0 * light.w;
				const Vec3 normal = Vec3::Cross(edge, toLight);
				if (!(normal.Length() > 1e-6f * edge.Length() * toLight.Length())) {
					continue;
				}
				Plane plane = Plane::FromPointNormal(p0, normal);
				f32 farthest = 0.0f;
				for (const Vec3& corner : corners) {
					const f32 distance = plane.SignedDistance(corner);
					if (std::abs(distance) > std::abs(farthest)) {
						farthest = distance;
					}
				}
				if (farthest < 0.0f) {
					plane = Plane(-plane.normal, -plane.distance);
				}
				add(plane);
			}
		}
		return volume;
	}

	CullVolume BuildCasterVolume(const Mat4& mapViewProjection, const Mat4& view, const Mat4& projection,
								 Vec2 receiverDepths, const Vec4& light, f32 margin) {
		const CullVolume map(Frustum::FromMatrix(mapViewProjection));
		CullVolume volume = BuildCasterVolume(view, projection, receiverDepths, light, margin);
		for (u32 i = 0; i < map.planeCount; ++i) {
			volume.planes[volume.planeCount++] = map.planes[i];
		}
		return volume;
	}

	RectI ShadowReceiverRect(const Mat4& mapViewProjection, const Mat4& view, const Mat4& projection,
							 Vec2 receiverDepths, u32 tileResolution, f32 marginTexels) {
		Plane faces[6];
		Vec3 corners[8];
		if (IsOblique(projection) || !std::isfinite(marginTexels) ||
			!ReceiverCorners(view, projection, ClipReceiverDepths(projection, receiverDepths), faces, corners)) {
			return RectI(0, 0, static_cast<i32>(tileResolution), static_cast<i32>(tileResolution));
		}
		const f32 side = static_cast<f32>(tileResolution);
		const f32 half = 0.5f * side;
		Vec2 low(std::numeric_limits<f32>::infinity());
		Vec2 high(-std::numeric_limits<f32>::infinity());
		for (const Vec3& corner : corners) {
			const Vec4 clip = mapViewProjection * Vec4(corner, 1.0f);
			const Vec2 texel(half + half * clip.x, half - half * clip.y);
			low = Vec2(std::min(low.x, texel.x), std::min(low.y, texel.y));
			high = Vec2(std::max(high.x, texel.x), std::max(high.y, texel.y));
		}
		auto range = [side, marginTexels](f32 from, f32 to) {
			const f32 first = std::clamp(std::floor(from - marginTexels), 0.0f, side - 1.0f);
			const f32 end = std::clamp(std::ceil(to + marginTexels), first + 1.0f, side);
			return Vec2I(static_cast<i32>(first), static_cast<i32>(end - first));
		};
		const Vec2I across = range(low.x, high.x);
		const Vec2I down = range(low.y, high.y);
		return RectI(across.x, down.x, across.y, down.y);
	}

	f32 ShadowReceiverRoom(const Mat4& mapViewProjection, const Mat4& view, const Mat4& projection, Vec2 receiverDepths, u32 tileResolution) {
		Plane faces[6];
		Vec3 corners[8];
		if (IsOblique(projection) || !ReceiverCorners(view, projection, ClipReceiverDepths(projection, receiverDepths), faces, corners)) {
			return -std::numeric_limits<f32>::infinity();
		}
		const f32 half = 0.5f * static_cast<f32>(tileResolution);
		const f32 depthTexels = half * mapViewProjection.GetRow(0).XYZ().Length() / mapViewProjection.GetRow(2).XYZ().Length();
		f32 room = std::numeric_limits<f32>::infinity();
		for (const Vec3& corner : corners) {
			const Vec4 clip = mapViewProjection * Vec4(corner, 1.0f);
			const f32 across = half * (1.0f - std::max(std::abs(clip.x), std::abs(clip.y)));
			room = std::min(room, std::min(across, depthTexels * std::min(clip.z, 1.0f - clip.z)));
		}
		return room;
	}

} // namespace Shalltear::GraphicsInternal
