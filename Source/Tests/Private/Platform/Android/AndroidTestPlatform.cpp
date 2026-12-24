#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/LinuxKernel/KernelTestPlatform.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidInput.h"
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

	bool PostsInput() {
		return HasDisplay();
	}

	bool OpensMoreWindows() {
		return false;
	}

	bool RunsEditor() {
		return false;
	}

	bool CompilesShaders() {
		return false;
	}

	bool RendersWithVulkan() {
		return true;
	}

	bool OptimizesDebugBuilds() {
		return true;
	}

	bool PresentsFrames() {
		return true;
	}

	bool HasUserHome() {
		return false;
	}

	bool HasContentFolder() {
		return false;
	}

	void PostKey(Handle<Window>, Key key, bool down, bool repeat) {
		Android::Record record;
		record.kind = Android::RecordKind::Key;
		for (i32 code = 1; code < 400 && record.input.code == 0; ++code) {
			record.input.code = Android::KeyFromKeyCode(code) == key ? code : 0;
		}
		record.input.down = down;
		record.input.repeat = repeat ? 1 : 0;
		Android::GetBridge().GetQueue().Post(record);
	}

	void PostText(Handle<Window>, char32_t codepoint) {
		Android::Record typed;
		typed.kind = Android::RecordKind::Key;
		typed.input.down = true;
		typed.input.character = static_cast<i32>(codepoint);
		Android::GetBridge().GetQueue().Post(typed);
		Android::Record lifted;
		lifted.kind = Android::RecordKind::Key;
		Android::GetBridge().GetQueue().Post(lifted);
	}

	void PostMouseMove(Handle<Window>, Vec2I clientPx) {
		Android::Record record;
		record.kind = Android::RecordKind::Mouse;
		record.input.action = static_cast<i32>(Android::MouseAction::Move);
		record.input.axes[0] = static_cast<f32>(clientPx.x);
		record.input.axes[1] = static_cast<f32>(clientPx.y);
		Android::GetBridge().GetQueue().Post(record);
	}

	void PostMouseButton(Handle<Window>, MouseButton button, bool down, Vec2I clientPx) {
		Android::Record record;
		record.kind = Android::RecordKind::Mouse;
		record.input.action = static_cast<i32>(down ? Android::MouseAction::Press : Android::MouseAction::Release);
		switch (button) {
		case MouseButton::Right:
			record.input.code = Android::BUTTON_SECONDARY;
			break;
		case MouseButton::Middle:
			record.input.code = Android::BUTTON_TERTIARY;
			break;
		case MouseButton::X1:
			record.input.code = Android::BUTTON_BACK;
			break;
		case MouseButton::X2:
			record.input.code = Android::BUTTON_FORWARD;
			break;
		default:
			record.input.code = Android::BUTTON_PRIMARY;
			break;
		}
		record.input.axes[0] = static_cast<f32>(clientPx.x);
		record.input.axes[1] = static_cast<f32>(clientPx.y);
		Android::GetBridge().GetQueue().Post(record);
	}

	void PostMouseWheel(Handle<Window>, Vec2 delta, Vec2I clientPx) {
		Android::Record record;
		record.kind = Android::RecordKind::Mouse;
		record.input.action = static_cast<i32>(Android::MouseAction::Scroll);
		record.input.axes[0] = static_cast<f32>(clientPx.x);
		record.input.axes[1] = static_cast<f32>(clientPx.y);
		record.input.axes[2] = delta.x;
		record.input.axes[3] = delta.y;
		Android::GetBridge().GetQueue().Post(record);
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

	bool IsExecutableRunning(const str&) {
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

	bool ShowsErrorDialogs() {
		return false;
	}

	DialogRun RunUntilErrorDialog(const str&, u32) {
		return {};
	}

	std::vector<IconImage> ReadWindowIcon(Handle<Window>) {
		return {};
	}

	std::vector<IconImage> ReadWindowIcon(LaunchedProcess*) {
		return {};
	}

	int RunTestMain(int argc, char** argv, int (*entry)(int, char**)) {
		return entry(argc, argv);
	}

} // namespace TestPlatform
