#include "Platform/FloatEnvironment.h"

namespace Shalltear::AudioImpl::FloatEnvironment {

	// WebAssembly has no float control register
	u32 FlushDenormals() noexcept [[clang::nonblocking]] {
		return 0;
	}

	void Restore(u32) noexcept [[clang::nonblocking]] {
	}

} // namespace Shalltear::AudioImpl::FloatEnvironment
