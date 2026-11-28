#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::AudioImpl::FloatEnvironment {

	u32 FlushDenormals() noexcept [[clang::nonblocking]];
	void Restore(u32 saved) noexcept [[clang::nonblocking]];

} // namespace Shalltear::AudioImpl::FloatEnvironment
