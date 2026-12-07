#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::ShaderTranslators {

	// spirv = 1 stage compiled for target. Return false + outError to fail import
	using TranslateFn = bool (*)(std::span<const u8> spirv, Vector<u8>& outBlob, str& outError);

	SHALLTEAR_CORE_API bool Register(ShaderTarget target, TranslateFn translate, u64 stamp, const void* owner);
	SHALLTEAR_CORE_API u32 UnregisterOwnedBy(const void* owner);
	SHALLTEAR_CORE_API bool IsRegistered(ShaderTarget target);

} // namespace Shalltear::ShaderTranslators
