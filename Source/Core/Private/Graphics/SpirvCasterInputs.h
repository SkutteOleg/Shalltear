#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {

	inline constexpr ShaderCasterInputs UNKNOWN_CASTER_INPUTS = ShaderCasterInputs::Frame | ShaderCasterInputs::MovedVertices;

	// optimized stages of Templates/CasterInputs.hlsli, clips = pixel stage used for depth
	SHALLTEAR_CORE_API ShaderCasterInputs ReadCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel, bool clips);

	// optimized stages of a raw shader, depth program's pixel stage when clips
	SHALLTEAR_CORE_API ShaderCasterInputs ReadRawCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel, bool clips);

} // namespace Shalltear
