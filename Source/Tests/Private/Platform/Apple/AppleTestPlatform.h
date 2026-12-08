#pragma once

#include "Shalltear/Core/Types.h"

#include <span>
#include <string_view>

#include <sys/types.h>

namespace TestPlatform::Apple {

	const char* SystemLibraryName();

	void SleepMs(u32 milliseconds);
	pid_t Spawn(const Shalltear::str& commandLine);
	bool WaitPid(pid_t child, u32 timeoutMs, Shalltear::i32& outExitCode);

	void RememberOpened(void* base, void* handle);

	Shalltear::str FindNeededOutside(const Shalltear::str& file, std::span<const std::string_view> allowedPrefixes);

} // namespace TestPlatform::Apple
