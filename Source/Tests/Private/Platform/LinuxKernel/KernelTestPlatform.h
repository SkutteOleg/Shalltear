#pragma once

#include "Shalltear/Core/Types.h"

#include <span>
#include <string_view>

#include <sys/types.h>

namespace TestPlatform::Kernel {

	using Shalltear::i32;
	using Shalltear::str;
	using Shalltear::u32;

	void SleepMs(u32 milliseconds);
	pid_t Spawn(const str& commandLine, bool dieWithParent);
	bool WaitPid(pid_t child, u32 timeoutMs, i32& outExitCode);

	const char* SystemLibraryName();
	void RememberOpened(void* base, void* handle);

	str FindNeededOutside(const str& file, std::span<const std::string_view> allowed);

} // namespace TestPlatform::Kernel
