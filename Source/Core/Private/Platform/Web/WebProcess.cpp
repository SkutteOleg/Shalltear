#include "Platform/Process.h"

#include "Shalltear/Core/Types.h"

#include <emscripten/emscripten.h>
#include <unistd.h>

namespace Shalltear::Platform {

	str GetExecutablePath() {
		return "/game/player.wasm";
	}

	str GetUserDataDirectory() {
		return {};
	}

	str GetUserHomeDirectory() {
		return {};
	}

	str GetUserPicturesDirectory() {
		return {};
	}

	str GetUserLanguage() {
		return "en";
	}

	// console = system log (no console sink to double each line)
	bool AcquireStandardOutput(bool) {
		return false;
	}

	void PrepareConsoleOutput() {
	}

	bool HasSystemLog() {
		return true;
	}

	void WriteSystemLog(LogLevel level, std::string_view line) {
		const bool problem = level == LogLevel::Fatal || level == LogLevel::Error || level == LogLevel::Warn;
		emscripten_log(problem ? EM_LOG_ERROR : 0, "%.*s", static_cast<int>(line.size()), line.data());
	}

	void WriteFatalSystemLog(std::string_view line) {
		WriteSystemLog(LogLevel::Fatal, line);
	}

	i32 GetThreadId() {
		return static_cast<i32>(::gettid());
	}

} // namespace Shalltear::Platform
