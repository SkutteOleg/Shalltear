#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include <dlfcn.h>
#include <unistd.h>

#include <X11/Xlib.h>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	class LinuxErrorDialogTest : public ::testing::Test {
	protected:
		fs::path _tools;
		str _path;
		str _display;
		str _wayland;

		void SetUp() override {
			_tools = fs::temp_directory_path() / ("shalltear_dialog_tools_" + std::to_string(::getpid()));
			fs::remove_all(_tools);
			fs::create_directories(_tools);
			_path = TestPlatform::GetEnvironment("PATH");
			_display = TestPlatform::GetEnvironment("DISPLAY");
			_wayland = TestPlatform::GetEnvironment("WAYLAND_DISPLAY");
			TestPlatform::SetEnvironment("PATH", _tools.generic_string());
			TestPlatform::SetEnvironment("DISPLAY", ":0");
			TestPlatform::SetEnvironment("WAYLAND_DISPLAY", "");
			TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", (_tools / "receipt.txt").generic_string());
		}

		void TearDown() override {
			TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
			TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "");
			TestPlatform::SetEnvironment("WAYLAND_DISPLAY", _wayland);
			TestPlatform::SetEnvironment("DISPLAY", _display);
			TestPlatform::SetEnvironment("PATH", _path);
			fs::remove_all(_tools);
		}

		void Install(const char* name) const {
			fs::copy_file(fs::path(FileSystem::GetExecutablePath().ToString()).parent_path() / "ShalltearToolStandIn", _tools / name);
		}

		void InstallScript(const char* name, std::string_view script) const {
			std::ofstream(_tools / name) << script;
			fs::permissions(_tools / name, fs::perms::owner_all);
		}

		str Receipt() const {
			std::ifstream file(_tools / "receipt.txt", std::ios::binary);
			return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		}
	};

	bool PointerIsFree() {
		static void* library = ::dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
		static const auto open = reinterpret_cast<decltype(&XOpenDisplay)>(::dlsym(library, "XOpenDisplay"));
		static const auto grab = reinterpret_cast<decltype(&XGrabPointer)>(::dlsym(library, "XGrabPointer"));
		static const auto close = reinterpret_cast<decltype(&XCloseDisplay)>(::dlsym(library, "XCloseDisplay"));
		Display* display = open(nullptr);
		if (!display) {
			return false;
		}
		const int status = grab(display, DefaultRootWindow(display), True, 0, GrabModeAsync, GrabModeAsync, 0, 0, CurrentTime);
		close(display);
		return status == GrabSuccess;
	}

	template <typename TDone>
	bool PumpUntil(TDone&& done) {
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < std::chrono::seconds(5)) {
			WindowSystem::PumpEvents();
			if (done()) {
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}

} // anonymous namespace

TEST_F(LinuxErrorDialogTest, FirstInstalledToolShowsIt) {
	EXPECT_FALSE(Application::ShowErrorDialog("Game", "No driver"));
	Install("xmessage");
	EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
	EXPECT_EQ(Receipt(), "RUN -center -title Game No driver\nEND\n");

	fs::remove(_tools / "receipt.txt");
	Install("kdialog");
	EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
	EXPECT_EQ(Receipt(), "RUN --title Game --error No driver\nEND\n");
}

TEST_F(LinuxErrorDialogTest, ClosedWithoutOkCountsAsShown) {
	Install("zenity");
	Install("kdialog");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "1");
	EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
	EXPECT_EQ(Receipt(), "RUN --error --no-markup --title=Game --text=No driver\nEND\n");
}

TEST_F(LinuxErrorDialogTest, ReapedToolCountsAsShown) {
	Install("zenity");
	Install("kdialog");
	const auto previous = std::signal(SIGCHLD, SIG_IGN);
	const bool shown = Application::ShowErrorDialog("Game", "No driver");
	std::signal(SIGCHLD, previous);
	EXPECT_TRUE(shown);
	EXPECT_EQ(Receipt(), "RUN --error --no-markup --title=Game --text=No driver\nEND\n");
}

TEST_F(LinuxErrorDialogTest, LockedMouseReachesTheDialog) {
	TestPlatform::SetEnvironment("DISPLAY", _display);
	WindowSystem::Initialize();
	WindowDesc desc;
	desc.clientSize = {320, 200};
	Handle<Shalltear::Window> window = WindowSystem::Create(desc);
	ASSERT_TRUE(window.IsValid());
	window->Focus();
	if (PumpUntil([&] { return window->IsFocused(); })) {
		window->SetCursorMode(CursorMode::Locked);
		EXPECT_TRUE(PumpUntil([] { return !PointerIsFree(); }));

		InstallScript("zenity", "#!/bin/sh\nexec /bin/sleep 0.5\n");
		std::atomic<bool> closed = false;
		std::atomic<bool> freed = false;
		std::thread other([&] {
			while (!closed && !freed) {
				freed = PointerIsFree();
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
		});
		EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
		closed = true;
		other.join();
		EXPECT_TRUE(freed);
		EXPECT_EQ(window->GetCursorMode(), CursorMode::Locked);
		EXPECT_TRUE(PumpUntil([] { return !PointerIsFree(); }));
	} else {
		ADD_FAILURE() << "the window wasn't focused";
	}
	WindowSystem::RequestDestroy(window);
	WindowSystem::PumpEvents();
	WindowSystem::Terminate();
}

TEST_F(LinuxErrorDialogTest, NoDisplayOpensNothing) {
	Install("zenity");
	TestPlatform::SetEnvironment("DISPLAY", "");
	EXPECT_FALSE(Application::ShowErrorDialog("Game", "No driver"));
	EXPECT_EQ(Receipt(), "");
	TestPlatform::SetEnvironment("WAYLAND_DISPLAY", "wayland-0");
	EXPECT_TRUE(Application::ShowErrorDialog("Game", "No driver"));
}
