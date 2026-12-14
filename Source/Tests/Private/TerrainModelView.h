#pragma once

#include "TerrainFixtures.h"

#include "Draw/Selection.h"

#include "Shalltear/Core/Math/MathUtil.h"

#include <cmath>

namespace TerrainTest {

	inline constexpr f64 MODEL_EYE_X = 700.0;
	inline constexpr f64 MODEL_EYE_Z = 300.0;
	inline constexpr f32 MODEL_HEIGHT_PX = 1080.0f;
	inline constexpr f32 MODEL_FOV_DEG = 60.0f;
	inline constexpr f32 MODEL_ASPECT = 1920.0f / 1080.0f;
	inline constexpr f32 MODEL_FAR = 8000.0f;

	inline f32 ModelScale() {
		return MODEL_HEIGHT_PX / (2.0f * std::tan(MODEL_FOV_DEG * 0.5f * Math::DEG_TO_RAD));
	}

	inline Plane PlaneThrough(const Vec3& normal, const Vec3& point) {
		const Vec3 unit = normal.Normalized();
		return Plane(unit, -Vec3::Dot(unit, point));
	}

	inline TerrainImpl::SelectionView ModelView(const Vec3& eye, const Vec3& forward, bool farPlane = true) {
		TerrainImpl::SelectionView view;
		view.viewpoint = eye;
		view.scale = ModelScale();
		view.perspective = true;
		view.pixelError = 2.0f;
		view.fullDistance = 256.0f;
		const Vec3 right = Vec3::Cross(Vec3::Up(), forward).Normalized();
		const Vec3 up = Vec3::Cross(forward, right);
		const f32 halfV = std::tan(MODEL_FOV_DEG * 0.5f * Math::DEG_TO_RAD);
		const f32 halfH = halfV * MODEL_ASPECT;
		view.planes[view.planeCount++] = PlaneThrough(forward * halfH + right, eye);
		view.planes[view.planeCount++] = PlaneThrough(forward * halfH - right, eye);
		view.planes[view.planeCount++] = PlaneThrough(forward * halfV + up, eye);
		view.planes[view.planeCount++] = PlaneThrough(forward * halfV - up, eye);
		if (farPlane) {
			view.planes[view.planeCount++] = Plane(forward * -1.0f, Vec3::Dot(forward, eye) + MODEL_FAR);
		}
		return view;
	}

	inline Vec3 ModelEye() {
		return Vec3(static_cast<f32>(MODEL_EYE_X), static_cast<f32>(ModelHeight(MODEL_EYE_X, MODEL_EYE_Z) + 2.0), static_cast<f32>(MODEL_EYE_Z));
	}

} // namespace TerrainTest
