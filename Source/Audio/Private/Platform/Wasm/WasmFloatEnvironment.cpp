#include "Platform/FloatEnvironment.h"

namespace Shalltear::AudioImpl::FloatEnvironment {

	u32 FlushDenormals() noexcept [[clang::nonblocking]] {
		return 0;
	}

	void Restore(u32) noexcept [[clang::nonblocking]] {
	}

} // namespace Shalltear::AudioImpl::FloatEnvironment
