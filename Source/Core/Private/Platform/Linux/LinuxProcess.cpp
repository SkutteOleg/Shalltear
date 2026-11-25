#include "Platform/Process.h"

#include "Platform/Services.h"
#include "Platform/XDGUserDirs.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>

#include <pwd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace Shalltear::Platform {

	str GetExecutablePath() {
		std::vector<char> buffer(1024);
		for (;;) {
			const ssize_t length = ::readlink("/proc/self/exe", buffer.data(), buffer.size());
			if (length < 0) {
				return {};
			}
			if (static_cast<size_t>(length) < buffer.size()) {
				return str(buffer.data(), static_cast<size_t>(length));
			}
			buffer.resize(buffer.size() * 2);
		}
	}

	str GetUserHomeDirectory() {
		if (const char* home = std::getenv("HOME"); home && *home) {
			return home;
		}
		if (const passwd* entry = ::getpwuid(::getuid()); entry && entry->pw_dir) {
			return entry->pw_dir;
		}
		return {};
	}

	str GetUserLanguage() {
		if (const char* list = std::getenv("LANGUAGE"); list && *list) {
			const std::string_view first = std::string_view(list).substr(0, std::string_view(list).find(':'));
			if (!first.empty()) {
				return str(first);
			}
		}
		for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
			if (const char* value = std::getenv(name); value && *value) {
				return value;
			}
		}
		return {};
	}

	str GetUserDataDirectory() {
		if (const char* config = std::getenv("XDG_CONFIG_HOME"); config && config[0] == '/') {
			return config;
		}
		const str home = GetUserHomeDirectory();
		return home.empty() ? str() : home + "/.config";
	}

	str GetUserPicturesDirectory() {
		const str home = GetUserHomeDirectory();
		const str config = GetUserDataDirectory();
		str text;
		if (!config.empty()) {
			std::ifstream file(config + "/user-dirs.dirs");
			text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		}
		str pictures = ParseXDGUserDir(text, "XDG_PICTURES_DIR", home);
		if (pictures.empty() && !home.empty()) {
			pictures = home + "/Pictures";
		}
		return pictures;
	}

	bool HasSystemLog() {
		return false;
	}

	void WriteSystemLog(LogLevel, std::string_view) {
	}

	void WriteFatalSystemLog(std::string_view) {
	}

	bool Services::OpenURL(std::string_view url) {
		str target(url);
		char shell[] = "/bin/sh";
		char flag[] = "-c";
		char script[] = "xdg-open \"$1\" >/dev/null 2>&1 &";
		char name[] = "sh";
		char* arguments[] = {shell, flag, script, name, target.data(), nullptr};
		pid_t child = 0;
		if (::posix_spawn(&child, shell, nullptr, nullptr, arguments, environ) != 0) {
			return false;
		}
		int status = 0;
		return ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
	}

	bool RunProcessCapture(const str& executable, std::span<const str> arguments, str& outOutput, i32& outExitCode) {
		outOutput.clear();
		outExitCode = -1;
		int pipeFds[2] = {-1, -1};
		if (::pipe(pipeFds) != 0) {
			return false;
		}
		const pid_t pid = ::fork();
		if (pid < 0) {
			::close(pipeFds[0]);
			::close(pipeFds[1]);
			return false;
		}
		if (pid == 0) {
			::close(pipeFds[0]);
			::dup2(pipeFds[1], STDOUT_FILENO);
			::dup2(pipeFds[1], STDERR_FILENO);
			::close(pipeFds[1]);
			std::vector<char*> argv;
			argv.reserve(arguments.size() + 2);
			argv.push_back(const_cast<char*>(executable.c_str()));
			for (const str& arg : arguments) {
				argv.push_back(const_cast<char*>(arg.c_str()));
			}
			argv.push_back(nullptr);
			::execv(executable.c_str(), argv.data());
			::_exit(127);
		}
		::close(pipeFds[1]);
		char buffer[4096];
		for (;;) {
			const ssize_t n = ::read(pipeFds[0], buffer, sizeof(buffer));
			if (n <= 0) {
				break;
			}
			outOutput.append(buffer, static_cast<size_t>(n));
		}
		::close(pipeFds[0]);
		int status = 0;
		::waitpid(pid, &status, 0);
		outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		return true;
	}

	bool SupportsBackgroundThreads() {
		return true;
	}

	u32 GetMaxJobWorkerCount() {
		return 0;
	}

	bool IsExternallyPaced() {
		return false;
	}

	void RunMainLoop(bool (*step)(void*), void (*onExit)(int, void*), void* user) {
		while (step && step(user)) {
		}
		if (onExit) {
			onExit(0, user);
		}
	}

} // namespace Shalltear::Platform
