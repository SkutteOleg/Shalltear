#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Library.h"
#include "Platform/Process.h"
#include "Platform/Web/WebProcess.h"

#include <cstdlib>

#include <unistd.h>

extern "C" int ShalltearTestsListThreads(Shalltear::u32* out, int capacity);
extern "C" int ShalltearTestsCanvasPresents();

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

		void NoPostedInput() {
			ADD_FAILURE() << "posted input isn't available on this platform";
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

	bool HasSockets() {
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

	void PostTouch(Handle<Window>, u32, TouchPhase, Vec2I) {
		NoPostedInput();
	}

	void PostFocus(Handle<Window>, bool) {
		NoPostedInput();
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

} // namespace TestPlatform
