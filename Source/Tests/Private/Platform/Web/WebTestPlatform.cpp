#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Library.h"
#include "Platform/Process.h"
#include "Platform/TextInputBackend.h"
#include "Platform/Web/WebBridge.h"
#include "Platform/Web/WebProcess.h"
#include "Platform/Web/Window/WebKeyMap.h"
#include "Window/WindowInternal.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <unistd.h>

extern "C" int ShalltearTestsListThreads(Shalltear::u32* out, int capacity);
extern "C" int ShalltearTestsCanvasPresents();
extern "C" Shalltear::i32 ShalltearTestsOrigin(char* buffer, Shalltear::i32 size);
extern "C" void ShalltearTestsPostFull(Shalltear::u32 kind, Shalltear::u32 flags, const Shalltear::i32* values, const Shalltear::f32* axes);

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

		constexpr i32 MOUSE_POINTER = 1;
		constexpr i32 LINE_MODE = 1;
		constexpr f32 LINES_PER_NOTCH = 3.0f;

		char32_t _highSurrogate = 0;

		void NoPostedInput() {
			ADD_FAILURE() << "posted input isn't available on this platform";
		}

		void Post(const Web::Record& record) {
			ShalltearTestsPostFull(static_cast<u32>(record.kind), record.flags, record.values, record.axes);
		}

		i32 PageButtonOf(MouseButton button) {
			switch (button) {
			case MouseButton::Middle:
				return 1;
			case MouseButton::Right:
				return 2;
			case MouseButton::X1:
				return 3;
			case MouseButton::X2:
				return 4;
			default:
				return 0;
			}
		}

	} // anonymous namespace

	struct HeldFile {};

	struct OutputPipe {};

	struct LaunchedProcess {};

	bool HasDisplay() {
		return false;
	}

	bool RunsEditor() {
		return false;
	}

	bool CompilesShaders() {
		return false;
	}

	bool PresentsFrames() {
		return ShalltearTestsCanvasPresents() >= 0;
	}

	bool RendersWithVulkan() {
		return false;
	}

	bool OptimizesDebugBuilds() {
		return false;
	}

	bool HasUserHome() {
		return false;
	}

	bool HasContentFolder() {
		return false;
	}

	bool HasGuardPages() {
		return false;
	}

	bool FlushesDenormals() {
		return false;
	}

	bool LoadsModules() {
		return false;
	}

	bool WatchesDirectories() {
		return false;
	}

	bool PostsInput() {
		return true;
	}

	bool OpensMoreWindows() {
		return false;
	}

	const Shalltear::TextInputBackend* DefaultTextInputBackend() {
		static const Shalltear::TextInputBackend unshared{};
		return &unshared;
	}

	bool HasSockets() {
		return false;
	}

	str PageOrigin() {
		char buffer[256];
		const i32 length = ShalltearTestsOrigin(buffer, static_cast<i32>(sizeof(buffer)));
		return length > 0 && length < static_cast<i32>(sizeof(buffer)) ? str(buffer, static_cast<size_t>(length)) : str();
	}

	void PostKey(Handle<Window>, Key key, bool down, bool repeat) {
		Web::Record record;
		record.kind = Web::RecordKind::Key;
		record.flags = (down ? static_cast<u32>(Web::InputFlag::Down) : 0) | (repeat ? static_cast<u32>(Web::InputFlag::Repeat) : 0);
		const std::string_view code = Web::CodeOfKey(key);
		std::memcpy(record.values, code.data(), std::min(code.size(), Web::CODE_WORDS * sizeof(i32)));
		Post(record);
	}

	void PostText(Handle<Window>, char32_t codepoint) {
		if (codepoint >= 0xD800 && codepoint < 0xDC00) {
			_highSurrogate = codepoint;
			return;
		}
		if (codepoint >= 0xDC00 && codepoint < 0xE000) {
			if (_highSurrogate == 0) {
				return;
			}
			codepoint = 0x10000 + ((_highSurrogate - 0xD800) << 10) + (codepoint - 0xDC00);
		}
		_highSurrogate = 0;
		Web::Record record;
		record.kind = Web::RecordKind::Key;
		record.flags = static_cast<u32>(Web::InputFlag::Down);
		record.values[Web::CODE_WORDS] = static_cast<i32>(codepoint);
		Post(record);
		record.flags = 0;
		Post(record);
	}

	void PostMouseMove(Handle<Window>, Vec2I clientPx) {
		Web::Record record;
		record.kind = Web::RecordKind::PointerMove;
		record.values[0] = clientPx.x;
		record.values[1] = clientPx.y;
		record.values[2] = MOUSE_POINTER;
		record.values[3] = static_cast<i32>(Web::PointerType::Mouse);
		Post(record);
	}

	void PostMouseButton(Handle<Window>, MouseButton button, bool down, Vec2I clientPx) {
		Web::Record record;
		record.kind = Web::RecordKind::PointerButton;
		record.values[0] = clientPx.x;
		record.values[1] = clientPx.y;
		record.values[2] = MOUSE_POINTER;
		record.values[3] = static_cast<i32>(Web::PointerType::Mouse);
		record.values[4] = PageButtonOf(button);
		record.values[5] = static_cast<i32>(down ? Web::PointerAction::Down : Web::PointerAction::Up);
		Post(record);
	}

	void PostMouseWheel(Handle<Window>, Vec2 wheel, Vec2I clientPx) {
		Web::Record record;
		record.kind = Web::RecordKind::Wheel;
		record.values[0] = clientPx.x;
		record.values[1] = clientPx.y;
		record.values[2] = LINE_MODE;
		record.axes[0] = wheel.x * LINES_PER_NOTCH;
		record.axes[1] = -wheel.y * LINES_PER_NOTCH;
		Post(record);
	}

	void PostTouch(Handle<Window>, u32 touchId, TouchPhase phase, Vec2I clientPx) {
		Web::Record record;
		record.kind = phase == TouchPhase::Moved ? Web::RecordKind::PointerMove : Web::RecordKind::PointerButton;
		record.values[0] = clientPx.x;
		record.values[1] = clientPx.y;
		record.values[2] = static_cast<i32>(touchId);
		record.values[3] = static_cast<i32>(Web::PointerType::Touch);
		record.values[5] = static_cast<i32>(phase == TouchPhase::Began	 ? Web::PointerAction::Down
											: phase == TouchPhase::Ended ? Web::PointerAction::Up
																		 : Web::PointerAction::Cancel);
		record.axes[0] = 1.0f;
		Post(record);
		WindowBackend::Pump();
	}

	void PostFocus(Handle<Window>, bool focused) {
		Web::Record record;
		record.kind = Web::RecordKind::Focus;
		record.values[0] = focused ? 1 : 0;
		Post(record);
	}

	void PostFocusMove(Handle<Window>, Handle<Window>) {
		NoPostedInput();
	}

	void PostClose(Handle<Window>) {
		NoPostedInput();
	}

	void PostWake(Handle<Window>) {
		Post(Web::Record{});
	}

	str GetEnvironment(const char* name) {
		const char* value = std::getenv(name);
		return value ? str(value) : str();
	}

	void SetEnvironment(const char* name, const str& value) {
		if (value.empty()) {
			::unsetenv(name);
		} else {
			::setenv(name, value.c_str(), 1);
		}
	}

	str RedirectUserData(const str& directory) {
		const str previous = Platform::GetUserDataDirectory();
		Platform::SetUserDataDirectory(directory);
		return previous;
	}

	str GetSystemSearchPath() {
		return {};
	}

	char GetSearchPathSeparator() {
		return ':';
	}

	bool ToolDirectoriesFollowEnvironment() {
		return false;
	}

	str GetAbsoluteRoot() {
		return "/";
	}

	size_t GetPageSize() {
		return static_cast<size_t>(::sysconf(_SC_PAGESIZE));
	}

	u8* AllocateGuarded(size_t) {
		return nullptr;
	}

	void FreeGuarded(u8*, size_t) {
	}

	void* AllocateAligned(size_t size, size_t alignment) {
		void* block = nullptr;
		const size_t accepted = alignment < sizeof(void*) ? sizeof(void*) : alignment;
		return ::posix_memalign(&block, accepted, size) == 0 ? block : nullptr;
	}

	void FreeAligned(void* block) {
		std::free(block);
	}

	void* ImageOf(const void* address) {
		return Platform::ImageBaseOf(address);
	}

	void* FindLoadedLibrary(std::string_view) {
		return nullptr;
	}

	void* GetSystemImage() {
		return nullptr;
	}

	void* OpenLibrary(const str&) {
		return nullptr;
	}

	void CloseLibrary(void*) {
	}

	void* FindSymbol(void*, const char*) {
		return nullptr;
	}

	bool OpenFileRefusesDelete() {
		return false;
	}

	bool OpenFileRefusesWriter() {
		return false;
	}

	bool StaticModulesShareTypeInfo() {
		return false;
	}

	bool DenyDirectoryWrites(const str&) {
		return false;
	}

	void AllowDirectoryWrites(const str&) {
	}

	bool DenyFileReads(const str&) {
		return false;
	}

	void AllowFileReads(const str&) {
	}

	bool FileNamesFoldCase() {
		return false;
	}

	const char* GetCommonImportName() {
		return "";
	}

	str MakeCompilerAlias(const str&, const str&) {
		return {};
	}

	bool MonitorsAlwaysReportRefreshRate() {
		return false;
	}

	bool ChangesDisplayModes() {
		return false;
	}

	bool BuildsCSharpPlayers() {
		return false;
	}

	bool IsExecutableRunning(const str&) {
		return false;
	}

	str FindSystemFont(std::string_view) {
		return {};
	}

	bool SystemFontsCover(char32_t) {
		return false;
	}

	HeldFile* HoldFile(const str&) {
		return nullptr;
	}

	void ReleaseFile(HeldFile*) {
	}

	OutputPipe* OpenOutputPipe() {
		return nullptr;
	}

	void CloseOutputPipeWriter(OutputPipe*) {
	}

	bool OutputPipeEnds(OutputPipe*, u32) {
		return false;
	}

	void CloseOutputPipe(OutputPipe*) {
	}

	u32 GetProcessId() {
		return static_cast<u32>(::getpid());
	}

	std::vector<u32> ListProcessThreads() {
		std::vector<u32> threads(64);
		for (;;) {
			const int count = ShalltearTestsListThreads(threads.data(), static_cast<int>(threads.size()));
			const bool fits = count <= static_cast<int>(threads.size());
			threads.resize(static_cast<size_t>(count));
			if (fits) {
				return threads;
			}
		}
	}

	bool ReadsThreadEntries() {
		return false;
	}

	std::vector<u32> ListImageThreads(void*) {
		return {};
	}

	bool IsArtifactKind(const str&, bool, str& outWhy) {
		outWhy = "no players are built on this platform";
		return false;
	}

	bool ReadsTextAsUTF8(const str&, str& outWhy) {
		outWhy.clear();
		return true;
	}

	str FindForeignDependency(const str&) {
		return {};
	}

	void BlankUnloadedSections(str&) {
	}

	ProcessResult RunProcess(const str&, u32) {
		return {};
	}

	str RunCommand(const str&, int& outExitCode) {
		outExitCode = -1;
		return {};
	}

	bool RunHelperProcess(int, char**, int&) {
		return false;
	}

	str GetEnvironmentProbeCommand(const char*, const str&, str& outUnsetText) {
		outUnsetText = "[]";
		return {};
	}

	str GetEditorProbeCommand(const str&) {
		return {};
	}

	str StageExternalEditor(const str&, str& outVariable) {
		outVariable = "HOME";
		return {};
	}

	LaunchedProcess* Launch(const str&) {
		return nullptr;
	}

	void Terminate(LaunchedProcess*) {
	}

	bool WaitForExit(LaunchedProcess*, u32, i32& outExitCode) {
		outExitCode = -1;
		return false;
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

	bool ExecutablesCarryIcons() {
		return false;
	}

	std::vector<IconImage> ReadExecutableIcon(const str&) {
		return {};
	}

	int RunTestMain(int argc, char** argv, int (*entry)(int, char**)) {
		return entry(argc, argv);
	}

	void SleepFor(f64 seconds) {
		if (seconds > 0.0) {
			std::this_thread::sleep_for(std::chrono::duration<f64>(seconds));
		}
	}

} // namespace TestPlatform
