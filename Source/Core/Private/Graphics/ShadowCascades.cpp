#include "ShadowCascades.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Shalltear::GraphicsInternal {

	namespace {

		inline constexpr Vec3 LightUp = Vec3(0.0f, 1.0f, 0.0f);

		// must match SHALLTEAR_CASCADE_BLEND_FRACTION in Shadows.hlsli
		inline constexpr f32 CASCADE_BLEND_FRACTION = 0.1f;

		inline constexpr f32 FIT_MARGIN = 1.1f;
		inline constexpr f32 FIT_STEPS_PER_OCTAVE = 4.0f;
		inline constexpr f32 FIT_FLOOR = 1.0f;
		inline constexpr u32 FIT_SHRINK_FRAMES = 30;

		Vec3 LookAtRight(const Vec3& direction) {
			const Mat4 basis = Mat4::LookAt(Vec3::Zero(), direction, LightUp);
			return Vec3(basis(0, 0), basis(0, 1), basis(0, 2));
		}

		// grid should only turn with light (no roll near zenith)
		Vec3 TransportRight(const Vec3& right, const Vec3& from, const Vec3& to) {
			const f32 cosine = Vec3::Dot(from, to);
			if (cosine < -0.9999f) {
				return LookAtRight(to);
			}
			const Vec3 axis = Vec3::Cross(from, to);
			const Vec3 turned = right * cosine + Vec3::Cross(axis, right) + axis * (Vec3::Dot(axis, right) / (1.0f + cosine));
			const Vec3 flat = (turned - to * Vec3::Dot(turned, to)).Normalized();
			return flat == Vec3::Zero() ? LookAtRight(to) : flat;
		}

	} // namespace

	CascadeSplits SolveCascadeSplits(f32 nearDepth, f32 shadowDistance, u32 count, f32 firstCascadeDistance) {
		CascadeSplits splits;
		splits.count = std::clamp(count, 1u, MAX_SHADOW_CASCADES);

		const f32 nearZ = std::max(nearDepth, 1e-3f);
		const f32 farZ = std::max(shadowDistance, nearZ * 1.001f);

		splits.depths[0] = nearZ;
		splits.depths[splits.count] = farZ;
		if (splits.count > 1) {
			const f32 first = !(firstCascadeDistance >= nearZ) ? nearZ : std::min(firstCascadeDistance, farZ);
			const f32 ratio = std::pow(farZ / first, 1.0f / static_cast<f32>(splits.count - 1));
			f32 depth = first;
			for (u32 i = 1; i < splits.count; ++i) {
				splits.depths[i] = depth;
				depth *= ratio;
			}
		}

		// strictly ascending (SelectCascade + slice spheres assume it)
		const f32 step = std::pow(farZ / nearZ, 1e-3f);
		for (u32 i = 1; i < splits.count; ++i) {
			splits.depths[i] = std::max(splits.depths[i], splits.depths[i - 1] * step);
		}
		for (u32 i = splits.count - 1; i >= 1; --i) {
			splits.depths[i] = std::min(splits.depths[i], splits.depths[i + 1] / step);
		}
		return splits;
	}

	u32 BuildCascadeViews(const Mat4& view, const Mat4& projection, const Vec3& lightDirection,
						  const CascadeSplits& splits, u32 tileResolution, f32 casterDistance,
						  CascadeGrid& grid, std::span<CascadeView> outViews) {
		const u32 written = std::min(splits.count, static_cast<u32>(outViews.size()));
		if (written == 0 || tileResolution == 0) {
			return 0;
		}

		const f32 diagonalX = std::abs(projection(0, 0));
		const f32 diagonalY = std::abs(projection(1, 1));
		const f32 tanHalfX = diagonalX > 1e-6f ? 1.0f / diagonalX : 1.0f;
		const f32 tanHalfY = diagonalY > 1e-6f ? 1.0f / diagonalY : 1.0f;

		const Mat4 inverseView = view.Inverse();
		const Vec3 camera(inverseView(0, 3), inverseView(1, 3), inverseView(2, 3));
		// normalizing again may move last bits each time
		const Vec3 direction = lightDirection == grid.direction ? lightDirection : lightDirection.Normalized();

		const bool turned = !(grid.direction == Vec3::Zero()) && !(grid.direction == direction);
		const Vec3 lastRight = grid.right;
		const Vec3 lastUp = Vec3::Cross(grid.direction, grid.right);
		if (grid.direction == Vec3::Zero()) {
			grid.right = LookAtRight(direction);
			std::fill(std::begin(grid.anchors), std::end(grid.anchors), Vec3::Zero());
		} else if (turned) {
			grid.right = TransportRight(grid.right, grid.direction, direction);
		}
		grid.direction = direction;
		const Vec3 right = grid.right;
		const Vec3 up = Vec3::Cross(direction, right);

		for (u32 i = 0; i < written; ++i) {
			const f32 sliceNear = splits.depths[i];
			const f32 sliceFar = splits.depths[i + 1];

			const f32 extentSquared = tanHalfX * tanHalfX + tanHalfY * tanHalfY;
			f32 centerDepth = (sliceFar + sliceNear) * (extentSquared + 1.0f) * 0.5f;
			centerDepth = std::min(centerDepth, sliceFar);

			f32 radius = 0.0f;
			for (u32 corner = 0; corner < 8; ++corner) {
				const f32 depth = (corner & 4) ? sliceFar : sliceNear;
				const f32 x = ((corner & 1) ? 1.0f : -1.0f) * depth * tanHalfX;
				const f32 y = ((corner & 2) ? 1.0f : -1.0f) * depth * tanHalfY;
				const f32 dz = depth - centerDepth;
				radius = std::max(radius, std::sqrt(x * x + y * y + dz * dz));
			}
			radius = std::max(radius, 1e-4f);

			const Vec4 centerView(0.0f, 0.0f, centerDepth, 1.0f);
			const Vec4 centerWorld = inverseView * centerView;

			const f32 texel = 2.0f * radius / static_cast<f32>(tileResolution);
			Vec3& anchor = grid.anchors[i];
			if (turned) {
				// turning grid should pivot on camera (not world origin)
				const Vec3 pivot = camera - anchor;
				const f32 x = Vec3::Dot(lastRight, pivot);
				const f32 y = Vec3::Dot(lastUp, pivot);
				anchor = camera + lastRight * (std::round(x / texel) * texel - x) + lastUp * (std::round(y / texel) * texel - y);
			}
			const Vec3 offset = Vec3(centerWorld.x, centerWorld.y, centerWorld.z) - anchor;
			const f32 x = std::floor(Vec3::Dot(right, offset) / texel) * texel;
			const f32 y = std::floor(Vec3::Dot(up, offset) / texel) * texel;
			const Vec3 center = anchor + right * x + up * y + direction * Vec3::Dot(direction, offset);

			const f32 backOff = radius + std::max(casterDistance, 0.0f);
			const Vec3 eye = center - direction * backOff;

			CascadeView& out = outViews[i];
			out.view = Mat4::FromRows(Vec4(right, -Vec3::Dot(right, eye)), Vec4(up, -Vec3::Dot(up, eye)),
									  Vec4(direction, -Vec3::Dot(direction, eye)), Vec4(0.0f, 0.0f, 0.0f, 1.0f));
			out.projection = Mat4::OrthographicReverseZ(-radius, radius, -radius, radius, 0.0f, backOff + radius);
			out.viewProjection = out.projection * out.view;
			out.worldTexelSize = texel;
			out.farDepth = sliceFar;
			out.readable = RectI(0, 0, static_cast<i32>(tileResolution), static_cast<i32>(tileResolution));
		}
		return written;
	}

	u32 CascadeTilesPerAxis(u32 count) {
		const u32 clamped = std::clamp(count, 1u, MAX_SHADOW_CASCADES);
		return clamped <= 1 ? 1u : 2u;
	}

	RectI CascadeAtlasRect(u32 index, u32 atlasSize, u32 count) {
		const u32 perAxis = CascadeTilesPerAxis(count);
		const i32 tile = static_cast<i32>(atlasSize / perAxis);
		const u32 wrapped = index % (perAxis * perAxis);
		return RectI(static_cast<i32>(wrapped % perAxis) * tile,
					 static_cast<i32>(wrapped / perAxis) * tile,
					 tile, tile);
	}

	Mat4 CascadeAtlasMatrix(const Mat4& viewProjection, const RectI& tile, u32 atlasSize) {
		const f32 atlas = static_cast<f32>(std::max(atlasSize, 1u));
		const f32 halfWidth = static_cast<f32>(tile.size.x) * 0.5f;
		const f32 halfHeight = static_cast<f32>(tile.size.y) * 0.5f;

		Mat4 toAtlas = Mat4::Identity();
		toAtlas(0, 0) = halfWidth / atlas;
		toAtlas(0, 3) = (static_cast<f32>(tile.position.x) + halfWidth) / atlas;
		toAtlas(1, 1) = -halfHeight / atlas;
		toAtlas(1, 3) = (static_cast<f32>(tile.position.y) + halfHeight) / atlas;
		return toAtlas * viewProjection;
	}

	u32 SelectCascade(const CascadeSplits& splits, f32 viewDepth) {
		for (u32 i = 0; i < splits.count; ++i) {
			if (viewDepth <= splits.depths[i + 1]) {
				return i;
			}
		}
		return splits.count;
	}

	void UpdateCascadeDepthFit(CascadeDepthFit& fit, f32 farthest) {
		if (!(farthest > 0.0f) || !std::isfinite(farthest)) {
			return;
		}
		const f32 octaves = std::ceil(std::log2(std::max(farthest * FIT_MARGIN, FIT_FLOOR)) * FIT_STEPS_PER_OCTAVE) / FIT_STEPS_PER_OCTAVE;
		const f32 wanted = std::exp2(octaves);
		if (wanted >= fit.applied) {
			fit.applied = wanted;
			fit.shrinkFrames = 0;
			return;
		}
		if (++fit.shrinkFrames >= FIT_SHRINK_FRAMES) {
			fit.applied = wanted;
			fit.shrinkFrames = 0;
		}
	}

	f32 ObjectShadowRadius(f32 needed, f32 previous) {
		const f32 octaves = std::ceil(std::log2(std::max(needed, 1e-3f)) * FIT_STEPS_PER_OCTAVE) / FIT_STEPS_PER_OCTAVE;
		const f32 step = std::exp2(octaves);
		return previous >= step && previous < step * 1.3f ? previous : step;
	}

	f32 ObjectShadowHalfSize(f32 radius, f32 marginTexels, u32 tileResolution) {
		const f32 resolution = static_cast<f32>(std::max(tileResolution, 1u));
		const f32 margin = std::clamp(2.0f * marginTexels / resolution, 0.0f, 0.5f);
		return std::max(radius, 1e-3f) / (1.0f - margin);
	}

	CascadeView BuildObjectShadowView(const Vec3& lightDirection, const Vec3& center, f32 radius,
									  f32 marginTexels, f32 reach, u32 tileResolution) {
		CascadeView out;
		const f32 resolution = static_cast<f32>(std::max(tileResolution, 1u));
		const f32 half = ObjectShadowHalfSize(radius, marginTexels, tileResolution);
		const Vec3 direction = lightDirection.Normalized();
		const f32 backOff = 2.0f * half;
		const Vec3 eye = center - direction * backOff;
		out.view = Mat4::LookAt(eye, center, LightUp);
		out.projection = Mat4::OrthographicReverseZ(-half, half, -half, half, 0.0f, backOff + half + std::max(reach, 0.0f));
		out.viewProjection = out.projection * out.view;
		out.worldTexelSize = 2.0f * half / resolution;
		return out;
	}

	Vec2 CascadeReceiverDepths(const CascadeSplits& splits, u32 index) {
		const f32 farDepth = splits.depths[index + 1];
		if (index == 0) {
			return Vec2(-std::numeric_limits<f32>::infinity(), farDepth);
		}
		const f32 previousFar = splits.depths[index];
		const f32 previousNear = index == 1 ? 0.0f : splits.depths[index - 1];
		return Vec2(previousFar - (previousFar - previousNear) * CASCADE_BLEND_FRACTION, farDepth);
	}

} // namespace Shalltear::GraphicsInternal
