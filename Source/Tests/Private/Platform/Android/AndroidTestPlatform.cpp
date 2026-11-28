#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/LinuxKernel/KernelTestPlatform.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidProcess.h"
#include "Platform/LinuxKernel/LinuxImages.h"
#include "Platform/Process.h"
#include "Window/WindowInternal.h"

#include <dlfcn.h>
#include <signal.h>
#include <sys/wait.h>

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

		void NoPostedInput() {
			ADD_FAILURE() << "posted input isn't available on this platform";
		}

	} // anonymous namespace

	struct LaunchedProcess {
		pid_t id = -1;
		bool reaped = false;
		i32 exitCode = -1;
	};

	bool HasDisplay() {
		return false;
	}

	bool RunsEditor() {
		return false;
	}

	bool CompilesShaders() {
		return false;
	}

	bool HasUserHome() {
		return false;
	}

	bool HasContentFolder() {
		return false;
	}

	void PostKey(Handle<Window>, Key, bool, bool) {
		NoPostedInput();
	}

	void PostText(Handle<Window>, char32_t) {
		NoPostedInput();
	}

	void PostMouseMove(Handle<Window>, Vec2I) {
		NoPostedInput();
	}

	void PostMouseButton(Handle<Window>, MouseButton, bool, Vec2I) {
		NoPostedInput();
	}

	void PostMouseWheel(Handle<Window>, Vec2, Vec2I) {
		NoPostedInput();
	}

	void PostTouch(Handle<Window>, u32 id, TouchPhase phase, Vec2I clientPx) {
		Android::Record record;
		record.kind = Android::RecordKind::Touch;
		switch (phase) {
		case TouchPhase::Began:
			record.input.action = static_cast<i32>(Android::TouchAction::Down);
			break;
		case TouchPhase::Ended:
			record.input.action = static_cast<i32>(Android::TouchAction::Up);
			break;
		case TouchPhase::Canceled:
			record.input.action = static_cast<i32>(Android::TouchAction::Cancel);
			break;
		default:
			record.input.action = static_cast<i32>(Android::TouchAction::Move);
			break;
		}
		record.input.code = static_cast<i32>(id);
		record.input.axes[0] = static_cast<f32>(clientPx.x);
		record.input.axes[1] = static_cast<f32>(clientPx.y);
		record.input.axes[2] = 1.0f;
		Android::GetBridge().GetQueue().Post(record);
		WindowBackend::Pump();
	}

	void PostFocus(Handle<Window>, bool focused) {
		Android::Record record;
		record.kind = Android::RecordKind::Focus;
		record.value = focused ? 1 : 0;
		Android::GetBridge().GetQueue().Post(record);
	}

	void PostFocusMove(Handle<Window>, Handle<Window>) {
		NoPostedInput();
	}

	void PostClose(Handle<Window>) {
		NoPostedInput();
	}

	void PostWake(Handle<Window>) {
		NoPostedInput();
	}

	str RedirectUserData(const str& directory) {
		const str previous = Platform::GetUserDataDirectory();
		Platform::SetUserDataDirectory(directory);
		return previous;
	}

	str GetSystemSearchPath() {
		return "/system/bin";
	}

	const char* Kernel::SystemLibraryName() {
		return "libc.so";
	}

	void* OpenLibrary(const str& path) {
		const str resolved = path.find('/') == str::npos ? "./" + path : path;
		void* handle = ::dlopen(resolved.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!handle) {
			return nullptr;
		}
		void* base = Platform::GetImageOfHandle(handle, resolved);
		if (!base) {
			::dlclose(handle);
			return nullptr;
		}
		Kernel::RememberOpened(base, handle);
		return base;
	}

	bool MonitorsAlwaysReportRefreshRate() {
		return false;
	}

	bool BuildsCSharpPlayers() {
		return false;
	}

	str FindSystemFont(std::string_view fileName) {
		const std::filesystem::path font = std::filesystem::path("/system/fonts") / fileName;
		std::error_code ec;
		return std::filesystem::is_regular_file(font, ec) ? font.generic_string() : str();
	}

	bool SystemFontsCover(char32_t) {
		return false;
	}

	str FindForeignDependency(const str& playerFile) {
		constexpr std::string_view Allowed[] = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so"};
		return Kernel::FindNeededOutside(playerFile, Allowed);
	}

	str StageExternalEditor(const str&, str& outVariable) {
		outVariable = "HOME";
		return {};
	}

	LaunchedProcess* Launch(const str& commandLine) {
		const pid_t child = Kernel::Spawn(commandLine, true);
		if (child < 0) {
			return nullptr;
		}
		LaunchedProcess* launched = new LaunchedProcess;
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
			process->reaped = Kernel::WaitPid(process->id, timeoutMs, process->exitCode);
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
