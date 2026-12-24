#pragma once

#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Input/Input.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/Window.h"

#include <string_view>
#include <utility>
#include <vector>

namespace Shalltear {
	struct TextInputBackend;
}

namespace TestPlatform {

	using Shalltear::Handle;
	using Shalltear::i32;
	using Shalltear::Key;
	using Shalltear::MouseButton;
	using Shalltear::str;
	using Shalltear::TouchPhase;
	using Shalltear::u32;
	using Shalltear::Vec2;
	using Shalltear::Vec2I;
	using Shalltear::Window;

	struct SharedTextInput {
		u32 begins = 0;
		u32 setStates = 0;
		u32 ends = 0;
		Shalltear::TextInputDesc desc;
		Shalltear::TextInputState state;
		Shalltear::u64 applied = 0;
		bool shown = false;
		bool holdCalls = false;
		std::vector<std::pair<Shalltear::TextInputState, Shalltear::u64>> held;
	};

	SharedTextInput& InstallSharedTextInput();
	void ApplyHeldTextCalls(size_t count);
	void RemoveSharedTextInput();
	const Shalltear::TextInputBackend* DefaultTextInputBackend();

	bool HasDisplay();
	bool RunsEditor();
	bool CompilesShaders();
	bool RendersWithVulkan();
	bool OptimizesDebugBuilds();
	bool PresentsFrames();
	bool HasUserHome();
	bool HasContentFolder();
	bool HasGuardPages();
	bool FlushesDenormals();
	bool LoadsModules();
	bool WatchesDirectories();
	bool HasSockets();
	bool PostsInput();
	bool OpensMoreWindows();
	str PageOrigin();

	void PostKey(Handle<Window> window, Key key, bool down, bool repeat = false);
	void PostText(Handle<Window> window, char32_t codepoint);
	void PostMouseMove(Handle<Window> window, Vec2I clientPx);
	void PostMouseButton(Handle<Window> window, MouseButton button, bool down, Vec2I clientPx);
	void PostMouseWheel(Handle<Window> window, Vec2 notches, Vec2I clientPx);
	void PostTouch(Handle<Window> window, u32 id, TouchPhase phase, Vec2I clientPx);
	void PostFocus(Handle<Window> window, bool focused);
	void PostFocusMove(Handle<Window> from, Handle<Window> to);
	void PostClose(Handle<Window> window);
	void PostWake(Handle<Window> window);

	str GetEnvironment(const char* name);
	void SetEnvironment(const char* name, const str& value);
	str RedirectUserData(const str& directory);
	str GetSystemSearchPath();
	char GetSearchPathSeparator();
	bool ToolDirectoriesFollowEnvironment();
	str GetAbsoluteRoot();

	size_t GetPageSize();
	Shalltear::u8* AllocateGuarded(size_t committedBytes);
	void FreeGuarded(Shalltear::u8* base, size_t committedBytes);
	void* AllocateAligned(size_t size, size_t alignment);
	void FreeAligned(void* block);

	void* ImageOf(const void* address);
	void* FindLoadedLibrary(std::string_view fileName);
	void* GetSystemImage();
	void* OpenLibrary(const str& path);
	void CloseLibrary(void* library);
	void* FindSymbol(void* library, const char* name);

	bool OpenFileRefusesDelete();
	bool OpenFileRefusesWriter();
	bool StaticModulesShareTypeInfo();
	bool DenyDirectoryWrites(const str& directory);
	void AllowDirectoryWrites(const str& directory);
	bool DenyFileReads(const str& file);
	void AllowFileReads(const str& file);
	bool FileNamesFoldCase();
	const char* GetCommonImportName();
	str MakeCompilerAlias(const str& compilerPath, const str& directory);
	bool MonitorsAlwaysReportRefreshRate();
	bool ChangesDisplayModes();
	bool BuildsCSharpPlayers();
	bool IsExecutableRunning(const str& path);

	str FindSystemFont(std::string_view fileName);
	bool SystemFontsCover(char32_t codepoint);

	struct HeldFile;
	HeldFile* HoldFile(const str& path);
	void ReleaseFile(HeldFile* file);

	struct OutputPipe;
	OutputPipe* OpenOutputPipe();
	void CloseOutputPipeWriter(OutputPipe* pipe);
	bool OutputPipeEnds(OutputPipe* pipe, u32 timeoutMilliseconds);
	void CloseOutputPipe(OutputPipe* pipe);

	u32 GetProcessId();
	std::vector<u32> ListProcessThreads();
	bool ReadsThreadEntries();
	std::vector<u32> ListImageThreads(void* image);

	bool IsArtifactKind(const str& file, bool windowed, str& outWhy);
	bool ReadsTextAsUTF8(const str& file, str& outWhy);
	str FindForeignDependency(const str& playerFile);
	void BlankUnloadedSections(str& binary);

	struct ProcessResult {
		bool started = false;
		bool exited = false;
		i32 exitCode = -1;
	};
	ProcessResult RunProcess(const str& commandLine, u32 timeoutMs);
	str RunCommand(const str& commandLine, int& outExitCode);

	bool RunHelperProcess(int argc, char** argv, int& outExitCode);
	int RunTestMain(int argc, char** argv, int (*entry)(int, char**));
	void SleepFor(Shalltear::f64 seconds);
	str GetEnvironmentProbeCommand(const char* name, const str& receiptPath, str& outUnsetText);
	str GetEditorProbeCommand(const str& receiptPath);
	str StageExternalEditor(const str& root, str& outVariable);

	struct LaunchedProcess;
	LaunchedProcess* Launch(const str& commandLine);
	void Terminate(LaunchedProcess* process);
	bool WaitForExit(LaunchedProcess* process, u32 timeoutMs, i32& outExitCode);
	bool WaitForWindow(LaunchedProcess* process, std::string_view title, u32 timeoutMs, str& outSeen);
	bool CloseWindow(LaunchedProcess* process);

	bool ShowsErrorDialogs();
	struct DialogRun {
		bool exited = false;
		i32 exitCode = -1;
		u32 dialogs = 0;
		str title;
		str text;
		str windows;
	};
	DialogRun RunUntilErrorDialog(const str& commandLine, u32 timeoutMs);

	struct IconImage {
		Vec2I size;
		std::vector<Shalltear::u8> rgba;
	};
	std::vector<IconImage> ReadWindowIcon(Handle<Window> window);
	std::vector<IconImage> ReadWindowIcon(LaunchedProcess* process);
	bool ExecutablesCarryIcons();
	std::vector<IconImage> ReadExecutableIcon(const str& file);

} // namespace TestPlatform
