#include "Platform/Process.h"

#include "Platform/Services.h"
#include "Platform/XDGUserDirs.h"

#include <cerrno>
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

	namespace {

		bool HasValue(const char* name) {
			const char* value = std::getenv(name);
			return value && *value;
		}

		bool RunDialogTool(std::vector<str> arguments) {
			std::vector<char*> argv;
			for (str& argument : arguments) {
				argv.push_back(argument.data());
			}
			argv.push_back(nullptr);
			pid_t child = 0;
			if (::posix_spawnp(&child, argv[0], nullptr, nullptr, argv.data(), environ) != 0) {
				return false;
			}
			int status = 0;
			while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
			}
			// zenity/kdialog exit code is 1 if closed without OK
			return WIFEXITED(status) && WEXITSTATUS(status) <= 1;
		}

	} // anonymous namespace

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

	bool Services::ShowErrorDialog(std::string_view title, std::string_view text) {
		if (!HasValue("DISPLAY") && !HasValue("WAYLAND_DISPLAY")) {
			return false;
		}
		const str caption(title);
		const str message(text);
		return RunDialogTool({"zenity", "--error", "--no-markup", "--title=" + caption, "--text=" + message}) ||
			   RunDialogTool({"kdialog", "--title", caption, "--error", message}) ||
			   RunDialogTool({"xmessage", "-center", "-title", caption, message});
	}

} // namespace Shalltear::Platform
