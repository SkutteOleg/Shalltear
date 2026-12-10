#include "Platform/EditorPlatform.h"
#include "Platform/NativeMenuBar.h"

#include <time.h>

namespace Shalltear::EditorPlatform {

	bool SpawnProcess(const str&, const SpawnOptions&, SpawnedProcess&, str& outError) {
		outError = "tools can't be started on this system";
		return false;
	}

	size_t ReadProcessOutput(void*, char*, size_t) {
		return 0;
	}

	void CancelProcessOutput(void*) {
	}

	void CloseProcessOutput(void*) {
	}

	bool TryWaitProcess(void*, i32& outExitCode) {
		outExitCode = -1;
		return true;
	}

	void KillProcess(void*) {
	}

	void ReleaseProcess(void*) {
	}

	bool RunOpenFileDialog(const EditorDialogs::FileDialogDesc&, Vector<str>&, str& outError) {
		outError = "this system has no file dialog";
		return false;
	}

	bool OpenWithDefaultApplication(const str&) {
		return false;
	}

	bool RevealInFileManager(const str&, bool) {
		return false;
	}

	std::string_view GetRevealInFileManagerLabel() {
		return "Show in File Manager";
	}

	bool ToLocalTime(std::time_t time, std::tm& out) {
		return ::localtime_r(&time, &out) != nullptr;
	}

	std::string_view GetHostPlatformName() {
		return "Android";
	}

	std::string_view GetExecutableSuffix() {
		return {};
	}

	str FindSystemTool(std::string_view name) {
		return str(name);
	}

	bool ProbeLocalPort(u16, std::string_view, str& reply, u32) {
		reply.clear();
		return false;
	}

	bool ListenLocal(u16, i64&, u16&, str& outError) {
		outError = "this platform's editor serves no pages";
		return false;
	}

	bool AcceptLocal(i64, i64&, u32) {
		return false;
	}

	SocketRead ReceiveLocal(i64, char*, u32, u32, u32& outCount) {
		outCount = 0;
		return SocketRead::Closed;
	}

	bool SendLocal(i64, std::string_view) {
		return false;
	}

	void CloseLocal(i64) {
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".so";
	}

	char GetSearchPathSeparator() {
		return ':';
	}

	bool FileNamesFoldCase() {
		return false;
	}

	std::string_view GetDebuggerType() {
		return {};
	}

	std::string_view GetDebuggerConsoleEntry() {
		return {};
	}

	void AppendDefaultToolDirectories(Vector<str>&) {
	}

	void AppendExternalEditorCandidates(Vector<ExternalEditorCandidate>&) {
	}

	bool ReadImportedLibraries(const Path&, Vector<str>&) {
		return false;
	}

	bool InstallNativeMenuBar(NativeMenuBarDesc) {
		return false;
	}

	void ClearNativeMenuBar() {
	}

	KeyMod GetNativeMenuModifiers() {
		return KeyMod::None;
	}

} // namespace Shalltear::EditorPlatform
