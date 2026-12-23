#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {

	inline constexpr ShaderCasterInputs UNKNOWN_CASTER_INPUTS = ShaderCasterInputs::Frame | ShaderCasterInputs::MovedVertices;

	// optimized stages of Templates/CasterInputs.hlsli, pixel may be empty
	SHALLTEAR_CORE_API ShaderCasterInputs ReadCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel);

	// optimized stages of a raw shader's depth program, pixel may be empty
	SHALLTEAR_CORE_API ShaderCasterInputs ReadRawCasterInputs(std::span<const u8> vertex, std::span<const u8> pixel);

} // namespace Shalltear
