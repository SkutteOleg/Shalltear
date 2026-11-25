#pragma once

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Types.h"

#include <ctime>
#include <span>
#include <string_view>

namespace Shalltear::Platform {

	str GetExecutablePath();

	str GetUserDataDirectory();
	str GetUserHomeDirectory();
	str GetUserPicturesDirectory();

	// raw OS form ("en-US", "ru_RU.UTF-8")
	str GetUserLanguage();

	bool AcquireStandardOutput(bool createConsole);
	void PrepareConsoleOutput();

	bool HasSystemLog();
	void WriteSystemLog(LogLevel level, std::string_view line);
	// written at once (a trap may end the process next)
	void WriteFatalSystemLog(std::string_view line);

	void ToLocalTime(std::time_t time, std::tm& out);

	i32 GetThreadId();
	bool RunProcessCapture(const str& executable, std::span<const str> arguments, str& outOutput, i32& outExitCode);

	bool SupportsBackgroundThreads();
	u32 GetMaxJobWorkerCount();

	bool IsExternallyPaced();

	void RunMainLoop(bool (*step)(void*), void (*onExit)(int, void*), void* user);

} // namespace Shalltear::Platform
