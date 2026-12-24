#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/RHITypes.h"

#include <span>

namespace Shalltear::RHI {

	struct SpirvRead {
		u32 set = 0;
		u32 binding = 0;
		TextureDimension dimension = TextureDimension::Texture2D;
		bool integer = false;
		bool multisampled = false;
	};

	SHALLTEAR_CORE_API bool FindSpirvReads(std::span<const u8> spirv, Vector<SpirvRead>& out);

} // namespace Shalltear::RHI
