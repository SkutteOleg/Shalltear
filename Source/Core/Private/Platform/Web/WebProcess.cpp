#include "Platform/Process.h"
#include "Platform/Web/WebProcess.h"

#include "Shalltear/Core/Types.h"

#include <emscripten/emscripten.h>
#include <unistd.h>

extern "C" int ShalltearHostExecutablePath(char* buffer, int capacity);

namespace Shalltear::Platform {

	namespace {

		constexpr u32 JOB_WORKER_LIMIT = 8;

		str& UserDataDirectory() {
			static str directory;
			return directory;
		}

	} // anonymous namespace

	void SetUserDataDirectory(const str& directory) {
		UserDataDirectory() = directory;
	}

	str GetExecutablePath() {
		static const str path = [] {
			char buffer[1024];
			const int length = ShalltearHostExecutablePath(buffer, static_cast<int>(sizeof(buffer)));
			const str given = length > 0 && length < static_cast<int>(sizeof(buffer)) ? str(buffer, static_cast<size_t>(length)) : str();
			return given.starts_with('/') ? given : str("/game/player.wasm");
		}();
		return path;
	}

	str GetUserDataDirectory() {
		return UserDataDirectory();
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

	u32 GetJobWorkerLimit() {
		return JOB_WORKER_LIMIT;
	}

} // namespace Shalltear::Platform
