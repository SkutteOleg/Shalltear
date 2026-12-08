#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Apple/AppleTestPlatform.h"

#include <filesystem>
#include <fstream>

#include <signal.h>
#include <sys/wait.h>

namespace TestPlatform {

	using namespace Shalltear;

	struct LaunchedProcess {
		pid_t id = -1;
		bool reaped = false;
		i32 exitCode = -1;
	};

	bool HasDisplay() {
		return false;
	}

	bool PostsInput() {
		return false;
	}

	bool OpensMoreWindows() {
		return false;
	}

	bool RunsEditor() {
		return true;
	}

	bool CompilesShaders() {
		return true;
	}

	bool RendersWithVulkan() {
		return false;
	}

	bool PresentsFrames() {
		return false;
	}

	bool HasUserHome() {
		return true;
	}

	bool HasContentFolder() {
		return true;
	}

	bool BuildsCSharpPlayers() {
		return false;
	}

	void PostKey(Handle<Window>, Key, bool, bool) {
	}

	void PostText(Handle<Window>, char32_t) {
	}

	void PostMouseMove(Handle<Window>, Vec2I) {
	}

	void PostMouseButton(Handle<Window>, MouseButton, bool, Vec2I) {
	}

	void PostMouseWheel(Handle<Window>, Vec2, Vec2I) {
	}

	void PostFocus(Handle<Window>, bool) {
	}

	void PostFocusMove(Handle<Window>, Handle<Window>) {
	}

	void PostClose(Handle<Window>) {
	}

	void PostWake(Handle<Window>) {
	}

	str RedirectUserData(const str& directory) {
		const str previous = GetEnvironment("XDG_CONFIG_HOME");
		SetEnvironment("XDG_CONFIG_HOME", directory);
		return previous;
	}

	str GetSystemSearchPath() {
		return "/usr/bin:/bin";
	}

	str FindForeignDependency(const str& playerFile) {
		constexpr std::string_view ALLOWED_PREFIXES[] = {
			"/usr/lib/",
			"/System/Library/Frameworks/",
			"/System/Library/PrivateFrameworks/",
		};
		return Apple::FindNeededOutside(playerFile, ALLOWED_PREFIXES);
	}

	str StageExternalEditor(const str& root, str& outVariable) {
		const std::filesystem::path programs = std::filesystem::path(root) / "home" / ".local" / "bin";
		std::filesystem::create_directories(programs);
		std::ofstream stub(programs / "code", std::ios::binary);
		stub << "stub";
		stub.close();
		std::filesystem::permissions(programs / "code", std::filesystem::perms::owner_all);
		outVariable = "HOME";
		return (std::filesystem::path(root) / "home").generic_string();
	}

	LaunchedProcess* Launch(const str& commandLine) {
		const pid_t child = Apple::Spawn(commandLine);
		if (child < 0) {
			return nullptr;
		}
		auto* launched = new LaunchedProcess;
		launched->id = child;
		return launched;
	}

	void Terminate(LaunchedProcess* process) {
		if (!process) {
			return;
		}
		if (!process->reaped) {
			::kill(process->id, SIGKILL);
			int status = 0;
			::waitpid(process->id, &status, 0);
		}
		delete process;
	}

	bool WaitForExit(LaunchedProcess* process, u32 timeoutMs, i32& outExitCode) {
		if (!process) {
			return false;
		}
		if (!process->reaped) {
			process->reaped = Apple::WaitPid(process->id, timeoutMs, process->exitCode);
		}
		outExitCode = process->exitCode;
		return process->reaped;
	}

	bool WaitForWindow(LaunchedProcess*, std::string_view, u32, str&) {
		return false;
	}

	bool CloseWindow(LaunchedProcess*) {
		return false;
	}

	std::vector<IconImage> ReadWindowIcon(Handle<Window>) {
		return {};
	}

	std::vector<IconImage> ReadWindowIcon(LaunchedProcess*) {
		return {};
	}

} // namespace TestPlatform
