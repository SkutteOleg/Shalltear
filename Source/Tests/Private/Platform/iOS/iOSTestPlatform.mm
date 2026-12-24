#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Input/InputInternal.h"
#include "Platform/Apple/AppleTestPlatform.h"
#include "Platform/Process.h"
#include "Platform/iOS/iOSBridge.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Application.h"

#import <Foundation/Foundation.h>

#include <cstring>
#include <filesystem>
#include <unistd.h>

namespace TestPlatform {

	using namespace Shalltear;

	struct LaunchedProcess {};

	namespace {

		int (*_pendingEntry)(int, char**) = nullptr;

		int RunWrappedEntry(int argc, char** argv) {
			@autoreleasepool {
				// point CWD at the staged bundle root so Checkout::Root() and prebuilt test shaders resolve
				NSString* resourcePath = [[NSBundle mainBundle] resourcePath];
				if (resourcePath && resourcePath.UTF8String) {
					const std::filesystem::path bundleRoot(resourcePath.UTF8String);
					std::error_code ec;
					if (std::filesystem::exists(bundleRoot / "LICENSE.txt", ec)) {
						::chdir(resourcePath.UTF8String);
					}
				}
			}
			return _pendingEntry ? _pendingEntry(argc, argv) : 1;
		}

	} // anonymous namespace

	int RunTestMain(int argc, char** argv, int (*entry)(int, char**)) {
		_pendingEntry = entry;
		return Shalltear::iOS::RunApplication(argc, argv, &RunWrappedEntry);
	}

	bool HasDisplay() {
		return Shalltear::iOS::IsApplicationRunning() && Shalltear::iOS::GetMetalLayer() != nullptr;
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
		return false;
	}

	bool PresentsFrames() {
		return HasDisplay();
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

	bool IsExecutableRunning(const str&) {
		return false;
	}

	void PostKey(Handle<Window>, Key key, bool down, bool repeat) {
		Shalltear::iOS::OnKeyEvent(key, down, repeat, KeyMod::None);
	}

	void PostText(Handle<Window>, char32_t codepoint) {
		Shalltear::iOS::OnTextCodepoint(codepoint);
	}

	void PostMouseMove(Handle<Window> window, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		InputEvent event;
		event.type = InputEventType::MouseMove;
		event.window = window;
		event.mousePosPx = clientPx;
		InputInternal::PushEvent(event);
	}

	void PostMouseButton(Handle<Window> window, MouseButton button, bool down, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		InputEvent event;
		event.type = down ? InputEventType::MouseDown : InputEventType::MouseUp;
		event.window = window;
		event.button = button;
		event.mousePosPx = clientPx;
		InputInternal::PushEvent(event);
	}

	void PostMouseWheel(Handle<Window> window, Vec2 notches, Vec2I clientPx) {
		if (!window.IsValid()) {
			return;
		}
		InputEvent event;
		event.type = InputEventType::MouseWheel;
		event.window = window;
		event.mousePosPx = clientPx;
		event.wheel = notches;
		InputInternal::PushEvent(event);
	}

	void PostTouch(Handle<Window>, u32 id, TouchPhase phase, Vec2I clientPx) {
		Shalltear::iOS::OnTouchEvent(id, phase, clientPx, 1.0f);
	}

	void PostFocus(Handle<Window>, bool focused) {
		Shalltear::iOS::OnAppActiveChanged(focused);
	}

	void PostFocusMove(Handle<Window>, Handle<Window>) {
	}

	void PostClose(Handle<Window>) {
		Application::Quit();
	}

	void PostWake(Handle<Window>) {
	}

	str RedirectUserData(const str& directory) {
		const str previous = Platform::GetUserDataDirectory();
		Shalltear::iOS::SetUserDataDirectoryOverride(directory);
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

	str StageExternalEditor(const str&, str& outVariable) {
		outVariable = "HOME";
		return {};
	}

	LaunchedProcess* Launch(const str&) {
		return nullptr;
	}

	void Terminate(LaunchedProcess* process) {
		delete process;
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

} // namespace TestPlatform
