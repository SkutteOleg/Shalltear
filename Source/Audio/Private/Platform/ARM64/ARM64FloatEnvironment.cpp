#include "Platform/FloatEnvironment.h"

namespace Shalltear::AudioImpl::FloatEnvironment {

	namespace {
		constexpr u64 FLUSH_TO_ZERO = 1ull << 24;
	} // anonymous namespace

	u32 FlushDenormals() noexcept [[clang::nonblocking]] {
		const u64 saved = __builtin_arm_rsr64("fpcr");
		__builtin_arm_wsr64("fpcr", saved | FLUSH_TO_ZERO);
		return static_cast<u32>(saved);
	}

	void Restore(u32 saved) noexcept [[clang::nonblocking]] {
		__builtin_arm_wsr64("fpcr", saved);
	}

} // namespace Shalltear::AudioImpl::FloatEnvironment
