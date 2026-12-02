#include "CameraRelative.h"

namespace Shalltear::GraphicsInternal {

	namespace {

		void Transform(const Mat4& matrix, const f64 (&in)[4], f64 (&out)[4]) {
			for (size_t row = 0; row < 4; ++row) {
				out[row] = static_cast<f64>(matrix(row, 0)) * in[0] + static_cast<f64>(matrix(row, 1)) * in[1] +
						   static_cast<f64>(matrix(row, 2)) * in[2] + static_cast<f64>(matrix(row, 3)) * in[3];
			}
		}

		Vec4 Narrow(const f64 (&value)[4]) {
			return Vec4(static_cast<f32>(value[0]), static_cast<f32>(value[1]), static_cast<f32>(value[2]), static_cast<f32>(value[3]));
		}

	} // namespace

	Vec4 ViewPositionOf(const Mat4& view, const Vec3& point) {
		const f64 position[4] = {point.x, point.y, point.z, 1.0};
		f64 viewPosition[4];
		Transform(view, position, viewPosition);
		return Narrow(viewPosition);
	}

	Vec4 ClipPositionOf(const Mat4& view, const Mat4& projection, const Vec3& point) {
		const f64 position[4] = {point.x, point.y, point.z, 1.0};
		f64 viewPosition[4];
		f64 clipPosition[4];
		Transform(view, position, viewPosition);
		Transform(projection, viewPosition, clipPosition);
		return Narrow(clipPosition);
	}

	Mat4 RelativeViewProjection(const Mat4& view, const Mat4& projection, const Vec3& origin) {
		Mat4 relative = projection * view;
		relative.SetColumn(3, ClipPositionOf(view, projection, origin));
		return relative;
	}

} // namespace Shalltear::GraphicsInternal
