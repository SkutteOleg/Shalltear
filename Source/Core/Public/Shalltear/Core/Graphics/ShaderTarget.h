#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear {

	enum class ShaderTarget : u8 {
		Spirv = 0,
		WGSL,
		MSL,
	};

} // namespace Shalltear
