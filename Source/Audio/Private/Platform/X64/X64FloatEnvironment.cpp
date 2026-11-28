#include "Platform/FloatEnvironment.h"

namespace Shalltear::AudioImpl::FloatEnvironment {

	namespace {
		constexpr u32 FLUSH_TO_ZERO = 0x8000u;
		constexpr u32 DENORMALS_ARE_ZERO = 0x0040u;
	} // anonymous namespace

	u32 FlushDenormals() noexcept [[clang::nonblocking]] {
		const u32 saved = __builtin_ia32_stmxcsr();
		__builtin_ia32_ldmxcsr(saved | FLUSH_TO_ZERO | DENORMALS_ARE_ZERO);
		return saved;
	}

	void Restore(u32 saved) noexcept [[clang::nonblocking]] {
		__builtin_ia32_ldmxcsr(saved);
	}

} // namespace Shalltear::AudioImpl::FloatEnvironment
