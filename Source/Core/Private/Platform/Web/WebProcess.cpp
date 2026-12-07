#include "Platform/Process.h"
#include "Platform/Web/WebProcess.h"

#include "Shalltear/Core/Types.h"

#include <unistd.h>

extern "C" {
int ShalltearHostExecutablePath(char* buffer, int capacity);
int ShalltearHostLanguage(char* buffer, int capacity);
void ShalltearHostWriteLog(int level, const char* text, int length);
}

namespace Shalltear::Platform {

	namespace {

		constexpr u32 JOB_WORKER_LIMIT = 8;

		str& UserDataDirectory() {
			static str directory = "/user";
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
		char buffer[128];
		const int length = ShalltearHostLanguage(buffer, static_cast<int>(sizeof(buffer)));
		return length > 0 && length < static_cast<int>(sizeof(buffer)) ? str(buffer, static_cast<size_t>(length)) : str();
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
		ShalltearHostWriteLog(static_cast<int>(level), line.data(), static_cast<int>(line.size()));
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
