#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "TerrainToolsAPI.h"

#include <span>

namespace Shalltear::TerrainTools {

	inline constexpr u32 PREVIEW_SIDE = 128;

	struct ReliefSource {
		// rows of width samples
		std::span<const u16> heights;
		u32 width = 0;
		u32 depth = 0;
		f32 sampleMeters = 1.0f;
		f32 heightStep = 1.0f / 128.0f;
	};

	// sRGB texels, outSize from the source's aspect
	SHALLTEAR_TERRAINTOOLS_API bool ShadeRelief(const ReliefSource& source, Vector<u8>& outTexels, Vec2I& outSize);

	struct LayerSource {
		std::span<const u8> color;
		Vec2I colorSize{};
		std::span<const u8> normal;
		Vec2I normalSize{};
		Color tint = Color::White();
	};

	// sRGB texels of PREVIEW_SIDE a side (2 texture repeats)
	SHALLTEAR_TERRAINTOOLS_API void ShadeLayer(const LayerSource& source, Vector<u8>& outTexels);

} // namespace Shalltear::TerrainTools
