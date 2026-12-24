#include "Edit/TerrainPreview.h"

#include "Shalltear/Core/Math/MathUtil.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainTools {

	namespace {

		constexpr f32 GROUND_R = 0.47f;
		constexpr f32 GROUND_G = 0.50f;
		constexpr f32 GROUND_B = 0.40f;
		constexpr f32 AMBIENT = 0.3f;

		f32 ToLinear(u8 value) {
			return std::pow(static_cast<f32>(value) / 255.0f, 2.2f);
		}

		u8 ToEncoded(f32 linear) {
			return static_cast<u8>(std::clamp(std::pow(std::max(linear, 0.0f), 1.0f / 2.2f), 0.0f, 1.0f) * 255.0f + 0.5f);
		}

		Vec3 LightDirection() {
			return Vec3(-1.0f, 1.5f, 0.8f).Normalized();
		}

		void Put(Vector<u8>& out, size_t at, f32 r, f32 g, f32 b) {
			out[at] = ToEncoded(r);
			out[at + 1] = ToEncoded(g);
			out[at + 2] = ToEncoded(b);
			out[at + 3] = 255;
		}

		const u8* Texel(std::span<const u8> texels, Vec2I size, f32 u, f32 v) {
			const i32 x = std::clamp(static_cast<i32>(u * static_cast<f32>(size.x)), 0, size.x - 1);
			const i32 y = std::clamp(static_cast<i32>(v * static_cast<f32>(size.y)), 0, size.y - 1);
			return texels.data() + (static_cast<size_t>(y) * static_cast<size_t>(size.x) + static_cast<size_t>(x)) * 4;
		}

	} // anonymous namespace

	bool ShadeRelief(const ReliefSource& source, Vector<u8>& outTexels, Vec2I& outSize) {
		if (source.width < 2 || source.depth < 2 || source.heights.size() < static_cast<size_t>(source.width) * source.depth) {
			return false;
		}
		const f32 aspect = static_cast<f32>(source.width - 1) / static_cast<f32>(source.depth - 1);
		outSize = aspect >= 1.0f ? Vec2I(static_cast<i32>(PREVIEW_SIDE), std::max(1, static_cast<i32>(static_cast<f32>(PREVIEW_SIDE) / aspect)))
								 : Vec2I(std::max(1, static_cast<i32>(static_cast<f32>(PREVIEW_SIDE) * aspect)), static_cast<i32>(PREVIEW_SIDE));
		outTexels.assign(static_cast<size_t>(outSize.x) * static_cast<size_t>(outSize.y) * 4, 0);
		const Vec3 light = LightDirection();
		auto height = [&](i32 x, i32 z) {
			x = std::clamp(x, 0, static_cast<i32>(source.width) - 1);
			z = std::clamp(z, 0, static_cast<i32>(source.depth) - 1);
			return static_cast<f32>(source.heights[static_cast<size_t>(z) * source.width + static_cast<size_t>(x)]) * source.heightStep;
		};
		for (i32 row = 0; row < outSize.y; ++row) {
			const i32 z = static_cast<i32>((static_cast<f32>(outSize.y - 1 - row) + 0.5f) / static_cast<f32>(outSize.y) * static_cast<f32>(source.depth - 1));
			for (i32 column = 0; column < outSize.x; ++column) {
				const i32 x = static_cast<i32>((static_cast<f32>(column) + 0.5f) / static_cast<f32>(outSize.x) * static_cast<f32>(source.width - 1));
				const f32 slopeX = (height(x + 1, z) - height(x - 1, z)) / (2.0f * source.sampleMeters);
				const f32 slopeZ = (height(x, z + 1) - height(x, z - 1)) / (2.0f * source.sampleMeters);
				const Vec3 normal = Vec3(-slopeX, 1.0f, -slopeZ).Normalized();
				const f32 lit = AMBIENT + (1.0f - AMBIENT) * std::max(0.0f, Vec3::Dot(normal, light));
				Put(outTexels, (static_cast<size_t>(row) * static_cast<size_t>(outSize.x) + static_cast<size_t>(column)) * 4, GROUND_R * lit, GROUND_G * lit,
					GROUND_B * lit);
			}
		}
		return true;
	}

	void ShadeLayer(const LayerSource& source, Vector<u8>& outTexels) {
		outTexels.assign(static_cast<size_t>(PREVIEW_SIDE) * PREVIEW_SIDE * 4, 0);
		const bool hasColor = source.colorSize.x > 0 && source.colorSize.y > 0 &&
							  source.color.size() >= static_cast<size_t>(source.colorSize.x) * static_cast<size_t>(source.colorSize.y) * 4;
		const bool hasNormal = source.normalSize.x > 0 && source.normalSize.y > 0 &&
							   source.normal.size() >= static_cast<size_t>(source.normalSize.x) * static_cast<size_t>(source.normalSize.y) * 4;
		const Vec3 light = Vec3(-0.5f, 0.5f, 0.7f).Normalized();
		constexpr f32 REPEATS = 2.0f;
		for (u32 row = 0; row < PREVIEW_SIDE; ++row) {
			for (u32 column = 0; column < PREVIEW_SIDE; ++column) {
				const f32 u = std::fmod((static_cast<f32>(column) + 0.5f) / static_cast<f32>(PREVIEW_SIDE) * REPEATS, 1.0f);
				const f32 v = std::fmod((static_cast<f32>(row) + 0.5f) / static_cast<f32>(PREVIEW_SIDE) * REPEATS, 1.0f);
				f32 r = 1.0f;
				f32 g = 1.0f;
				f32 b = 1.0f;
				if (hasColor) {
					const u8* texel = Texel(source.color, source.colorSize, u, v);
					r = ToLinear(texel[0]);
					g = ToLinear(texel[1]);
					b = ToLinear(texel[2]);
				}
				Vec3 normal(0.0f, 0.0f, 1.0f);
				if (hasNormal) {
					const u8* texel = Texel(source.normal, source.normalSize, u, v);
					normal = Vec3(static_cast<f32>(texel[0]) / 127.5f - 1.0f, static_cast<f32>(texel[1]) / 127.5f - 1.0f,
								  std::max(0.0f, static_cast<f32>(texel[2]) / 127.5f - 1.0f));
					normal = normal.LengthSquared() > 0.0f ? normal.Normalized() : Vec3(0.0f, 0.0f, 1.0f);
				}
				const f32 lit = AMBIENT + (1.0f - AMBIENT) * std::max(0.0f, Vec3::Dot(normal, light));
				Put(outTexels, (static_cast<size_t>(row) * PREVIEW_SIDE + column) * 4, r * source.tint.r * lit, g * source.tint.g * lit, b * source.tint.b * lit);
			}
		}
	}

} // namespace Shalltear::TerrainTools
