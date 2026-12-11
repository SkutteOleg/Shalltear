#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/EditorConsole.h"

#include "BatchBuild.h"
#include "Android/AndroidDebug.h"
#include "Android/AndroidDevices.h"
#include "Android/AndroidRun.h"
#include "Targets/AndroidTarget.h"
#include "TestPlatform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view DeviceList = "List of devices attached\n"
											"0123456789ABCDEF       device usb:1-1 product:panther model:Pixel_7 device:panther transport_id:3\n"
											"emulator-5554          device product:sdk_gphone64_x86_64 model:sdk_gphone64_x86_64 device:emu64xa transport_id:1\n"
											"R58M123ABC             unauthorized usb:1-2 transport_id:4\n"
											"HT7A1B234567           offline transport_id:5\n"
											"ZY22ABCDEF             no permissions (missing udev rules? user is in the plugdev group); see "
											"[http://developer.android.com/tools/device.html] usb:1-3 transport_id:6\n";

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	str ReadFile(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	class ScopedVariables {
	public:
		ScopedVariables(std::initializer_list<std::pair<const char*, str>> variables) {
			for (const auto& [name, value] : variables) {
				_previous.emplace_back(name, TestPlatform::GetEnvironment(name));
				TestPlatform::SetEnvironment(name, value);
			}
		}

		~ScopedVariables() {
			for (auto it = _previous.rbegin(); it != _previous.rend(); ++it) {
				TestPlatform::SetEnvironment(it->first.c_str(), it->second);
			}
		}

		ScopedVariables(const ScopedVariables&) = delete;
		ScopedVariables& operator=(const ScopedVariables&) = delete;
	private:
		std::vector<std::pair<std::string, str>> _previous;
	};

	class AndroidRunTest : public ::testing::Test {
	protected:
		fs::path _root;
		AndroidTools _tools;

		void SetUp() override {
			if (!TestPlatform::RunsEditor()) {
				GTEST_SKIP() << "no child processes on this platform";
			}
			_root = MakeRoot("androidrun");
			std::error_code ec;
			fs::copy_file(fs::path(FileSystem::GetExecutablePath().ToString()).parent_path() / ("ShalltearToolStandIn" SLT_TEST_EXE_SUFFIX),
						  _root / ("adb" SLT_TEST_EXE_SUFFIX), ec);
			ASSERT_FALSE(ec) << ec.message();
			_tools.adb = (_root / ("adb" SLT_TEST_EXE_SUFFIX)).generic_string();
		}

		void TearDown() override {
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		AndroidRun::Options Options() const {
			AndroidRun::Options options;
			options.projectPath = _root.generic_string();
			options.artifact = (_root / "Pocket.apk").generic_string();
			options.packageName = "com.pocket.game";
			options.arguments = "--frames 9";
			options.workFolder = (_root / "run").generic_string();
			return options;
		}

		void RunToEnd(AndroidRun::Run& run, Vector<AndroidDevices::LogLine>& lines) const {
			run.Start();
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (!run.IsFinished() && std::chrono::steady_clock::now() < deadline) {
				run.Pump();
				run.TakeLines(lines);
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			run.TakeLines(lines);
		}

		str Receipt() const { return ReadFile(_root / "receipt.txt"); }

		str ReceiptPath() const { return (_root / "receipt.txt").generic_string(); }
	};

} // anonymous namespace

TEST(AndroidDevicesTest, ParsesTheDeviceList) {
	Vector<AndroidDevices::Device> devices;
	AndroidDevices::ParseDeviceList(DeviceList, devices);
	ASSERT_EQ(devices.size(), 5u);
	EXPECT_EQ(devices[0].serial, "0123456789ABCDEF");
	EXPECT_EQ(devices[0].state, AndroidDevices::DeviceState::Ready);
	EXPECT_EQ(devices[0].model, "Pixel_7");
	EXPECT_FALSE(devices[0].emulator);
	EXPECT_TRUE(devices[1].emulator);
	EXPECT_EQ(devices[1].state, AndroidDevices::DeviceState::Ready);
	EXPECT_EQ(devices[2].state, AndroidDevices::DeviceState::Unauthorized);
	EXPECT_EQ(devices[3].state, AndroidDevices::DeviceState::Offline);
	EXPECT_EQ(devices[4].state, AndroidDevices::DeviceState::NoPermissions);
	EXPECT_EQ(AndroidDevices::DescribeDevice(devices[0]), "Pixel_7 (0123456789ABCDEF)");
	EXPECT_EQ(AndroidDevices::DescribeDevice(devices[2]), "R58M123ABC, not authorized");

	AndroidDevices::Device chosen;
	str error;
	EXPECT_FALSE(AndroidDevices::ChooseDevice(devices, "", chosen, error));
	EXPECT_NE(error.find("2 Android devices are connected"), str::npos) << error;
	ASSERT_TRUE(AndroidDevices::ChooseDevice(devices, "emulator-5554", chosen, error)) << error;
	EXPECT_EQ(chosen.serial, "emulator-5554");
	EXPECT_FALSE(AndroidDevices::ChooseDevice(devices, "HT7A1B234567", chosen, error));
	EXPECT_EQ(error, "device 'HT7A1B234567' is offline. Reconnect it (or start the emulator again).");
	EXPECT_FALSE(AndroidDevices::ChooseDevice({}, "", chosen, error));
	EXPECT_EQ(error, "no Android device is connected. Plug one in + allow USB debugging (or start an emulator).");
	EXPECT_FALSE(AndroidDevices::ChooseDevice(std::span(devices).subspan(2, 1), "", chosen, error));
	EXPECT_EQ(error, "device 'R58M123ABC' hasn't authorized this computer. Accept the prompt on the device.");
}

TEST(AndroidDevicesTest, ParsesAnEngineLine) {
	AndroidDevices::LogLine line;
	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:01.123  4321  4350 I Shalltear: [Game] score 10 @Source/Game.cpp:42\r", line));
	EXPECT_EQ(line.level, LogLevel::Info);
	EXPECT_EQ(line.pid, 4321u);
	EXPECT_EQ(line.tag, "Shalltear");
	EXPECT_EQ(line.category, "Game");
	EXPECT_EQ(line.message, "score 10");
	EXPECT_EQ(line.file, "Source/Game.cpp");
	EXPECT_EQ(line.line, 42u);

	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:02.000  4321  4321 W Shalltear: [Render] slow frame: 40 ms", line));
	EXPECT_EQ(line.level, LogLevel::Warn);
	EXPECT_EQ(line.message, "slow frame: 40 ms");
	EXPECT_TRUE(line.file.empty());

	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:03.000  4321  4321 E AndroidRuntime: FATAL EXCEPTION: main", line));
	EXPECT_EQ(line.level, LogLevel::Error);
	EXPECT_EQ(line.tag, "AndroidRuntime");
	EXPECT_EQ(line.message, "FATAL EXCEPTION: main");
	EXPECT_TRUE(line.category.empty());

	i32 code = -1;
	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:04.000  4321  4321 I Shalltear: [Application] game exited with code 3", line));
	ASSERT_TRUE(AndroidDevices::ParseExitLine(line, code));
	EXPECT_EQ(code, 3);
	EXPECT_FALSE(AndroidDevices::ParseLogLine("--------- beginning of main", line));
	EXPECT_FALSE(AndroidDevices::ParseLogLine("", line));
}

TEST(AndroidDevicesTest, OriginBecomesAClickableRow) {
	const fs::path root = MakeRoot("androidorigin");
	fs::create_directories(root / "Source");
	std::ofstream(root / "Source" / "Game.cpp") << "int main() {}\n";
	EditorConsole::Initialize();
	EditorConsole::Clear();
	AndroidDevices::LogLine line;
	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:01.123  4321  4350 E Shalltear: [Game] broke @Source/Game.cpp:7", line));
	AndroidRun::PushToConsole(root.generic_string(), line);
	ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 13:45:01.124  4321  4350 E Shalltear: [Core] elsewhere @Engine/Core.cpp:9", line));
	AndroidRun::PushToConsole(root.generic_string(), line);
	Vector<ConsoleEntry> rows;
	EditorConsole::ReadSince(0, rows);
	EditorConsole::Clear();
	EditorConsole::Terminate();
	std::error_code ec;
	const str expected = fs::weakly_canonical(root / "Source" / "Game.cpp", ec).generic_string();
	fs::remove_all(root, ec);

	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(rows[0].level, LogLevel::Error);
	EXPECT_EQ(rows[0].category, "Game");
	EXPECT_EQ(rows[0].message, "broke");
	EXPECT_EQ(rows[0].file, expected);
	EXPECT_EQ(rows[0].line, 7u);
	EXPECT_TRUE(rows[0].clickable);
	EXPECT_EQ(rows[1].category, "Core");
	EXPECT_TRUE(rows[1].file.empty());
	EXPECT_FALSE(rows[1].clickable);
}

TEST(AndroidDevicesTest, CommandsQuoteForTheDevice) {
	AndroidTools tools;
	tools.adb = "adb";
	const str start = AndroidDevices::MakeStartCommand(tools, "emulator-5554", "com.pocket.game", "", "--name it's");
	EXPECT_NE(start.find(" -s \"emulator-5554\" shell am start -W -n"), str::npos) << start;
	EXPECT_NE(start.find("dev.shalltear.player.PlayerActivity"), str::npos) << start;
	EXPECT_NE(start.find("--es args \"'--name it'\\''s'\""), str::npos) << start;
	EXPECT_EQ(AndroidDevices::MakeStartCommand(tools, "", "com.pocket.game", "", "").find("--es args"), str::npos);
	EXPECT_NE(AndroidDevices::MakeStartCommand(tools, "", "com.pocket.game", "com.pocket.game.GameActivity", "").find("-n \"com.pocket.game\"/com.pocket.game.GameActivity"),
			  str::npos);
	const str log = AndroidDevices::MakeLogCommand(tools, "emulator-5554", "1700000000.000");
	EXPECT_NE(log.find(" logcat -v threadtime -T \"1700000000.000\" Shalltear:V AndroidRuntime:V DEBUG:V libc:V ActivityManager:E *:S"), str::npos) << log;
	EXPECT_NE(AndroidDevices::MakeStopCommand(tools, "emulator-5554", "com.pocket.game").find(" shell am force-stop \"com.pocket.game\""), str::npos);
}

TEST(AndroidDevicesTest, UsesTheRunningServer) {
	AndroidTools tools;
	Vector<str> calls;
	AndroidDevices::ServerOptions options;
	options.port = 5099;
	options.run = [&calls](const str& arguments, str& output) {
		calls.push_back(arguments);
		output = arguments == "version" ? "Android Debug Bridge version 1.0.41\nVersion 37.0.3\n" : "";
		return true;
	};
	u16 probed = 0;
	options.probe = [&probed](u16 port, std::string_view request, str& reply) {
		probed = port;
		EXPECT_EQ(request, "000chost:version");
		reply = "OKAY00040029";
		return true;
	};
	str error;
	EXPECT_EQ(AndroidDevices::QueryServerVersion(options), 41u);
	ASSERT_TRUE(AndroidDevices::EnsureServer(tools, options, error)) << error;
	EXPECT_EQ(probed, 5099);
	EXPECT_EQ(std::count(calls.begin(), calls.end(), "start-server"), 0);

	options.probe = [](u16, std::string_view, str& reply) {
		reply = "OKAY00040028";
		return true;
	};
	EXPECT_FALSE(AndroidDevices::EnsureServer(tools, options, error));
	EXPECT_NE(error.find("an adb server of another version (40, this editor's adb is 41)"), str::npos) << error;

	calls.clear();
	options.probe = [](u16, std::string_view, str&) { return false; };
	ASSERT_TRUE(AndroidDevices::EnsureServer(tools, options, error)) << error;
	ASSERT_EQ(calls.size(), 1u);
	EXPECT_EQ(calls[0], "start-server");
}

TEST(AndroidDevicesTest, BatchRunOptionsParse) {
	const char* withSerial[] = {"Shalltear", "--project", "Game", "--build", "Phone", "--run", "emulator-5554", "--frames", "120"};
	const BatchBuildOptions first = ParseBatchBuildOptions(static_cast<int>(std::size(withSerial)), const_cast<char**>(withSerial));
	EXPECT_TRUE(first.run);
	EXPECT_EQ(first.runSerial, "emulator-5554");
	EXPECT_EQ(first.frames, 120u);
	const char* bare[] = {"Shalltear", "--build", "Phone", "--run", "--frames", "4"};
	const BatchBuildOptions second = ParseBatchBuildOptions(static_cast<int>(std::size(bare)), const_cast<char**>(bare));
	EXPECT_TRUE(second.run);
	EXPECT_TRUE(second.runSerial.empty());
	EXPECT_EQ(second.frames, 4u);
}

TEST_F(AndroidRunTest, RunEndsWithTheGamesExitCode) {
	const ScopedVariables variables{
		{"ANDROID_ADB_SERVER_PORT", "1"},
		{"SLT_TEST_STAND_IN_RECEIPT", ReceiptPath()},
		{"SLT_TEST_STAND_IN_SAY_devices", "List of devices attached\nemulator-5554\tdevice model:sdk_gphone64_x86_64\n"},
		{"SLT_TEST_STAND_IN_SAY_install", "Performing Streamed Install\nSuccess"},
		{"SLT_TEST_STAND_IN_SAY_date", "1700000000"},
		{"SLT_TEST_STAND_IN_SAY_start", "Starting: Intent { cmp=com.pocket.game/dev.shalltear.player.PlayerActivity }\nStatus: ok"},
		{"SLT_TEST_STAND_IN_SAY_pidof", "4321"},
		{"SLT_TEST_STAND_IN_SAY_logcat", "11-27 13:45:01.100  4321  4350 I Shalltear: [Game] started @Source/Game.cpp:3\n"
										 "11-27 13:45:01.200  4321  4350 I Shalltear: [Application] game exited with code 3"},
	};
	AndroidRun::Run run(Options(), _tools);
	Vector<AndroidDevices::LogLine> lines;
	RunToEnd(run, lines);
	EXPECT_EQ(run.GetStage(), AndroidRun::Stage::Done) << run.GetError();
	EXPECT_EQ(run.GetSerial(), "emulator-5554");
	ASSERT_TRUE(run.HasExitCode());
	EXPECT_EQ(run.GetExitCode(), 3);
	EXPECT_FALSE(run.HasStoppedResponding());
	ASSERT_EQ(lines.size(), 2u);
	EXPECT_EQ(lines[0].message, "started");
	EXPECT_EQ(lines[0].file, "Source/Game.cpp");
	const str receipt = Receipt();
	EXPECT_NE(receipt.find("RUN start-server"), str::npos) << receipt;
	EXPECT_NE(receipt.find("RUN devices -l"), str::npos) << receipt;
	EXPECT_NE(receipt.find("RUN -s emulator-5554 install -r"), str::npos) << receipt;
	EXPECT_NE(receipt.find("RUN -s emulator-5554 shell am force-stop com.pocket.game"), str::npos) << receipt;
	EXPECT_NE(receipt.find("logcat -v threadtime -T 1700000000.000"), str::npos) << receipt;
	EXPECT_NE(receipt.find("--es args '--frames 9'"), str::npos) << receipt;
}

TEST_F(AndroidRunTest, SigningMismatchIsReported) {
	const ScopedVariables variables{
		{"ANDROID_ADB_SERVER_PORT", "1"},
		{"SLT_TEST_STAND_IN_RECEIPT", ReceiptPath()},
		{"SLT_TEST_STAND_IN_SAY_devices", "List of devices attached\nemulator-5554\tdevice\n"},
		{"SLT_TEST_STAND_IN_SAY_install", "Performing Streamed Install\nadb: failed to install Pocket.apk: Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: "
										  "Existing package com.pocket.game signatures do not match newer version; ignoring!]"},
		{"SLT_TEST_STAND_IN_EXIT_install", "1"},
	};
	AndroidRun::Run run(Options(), _tools);
	Vector<AndroidDevices::LogLine> lines;
	RunToEnd(run, lines);
	EXPECT_EQ(run.GetStage(), AndroidRun::Stage::Failed);
	EXPECT_EQ(run.GetError(), "the installed build has another signing key. Uninstall it on the device -> build again.");
	EXPECT_FALSE(run.HasExitCode());
	EXPECT_EQ(Receipt().find("am start"), str::npos);
}

TEST_F(AndroidRunTest, UnauthorizedIsReported) {
	const ScopedVariables variables{
		{"ANDROID_ADB_SERVER_PORT", "1"},
		{"SLT_TEST_STAND_IN_RECEIPT", ReceiptPath()},
		{"SLT_TEST_STAND_IN_SAY_devices", "List of devices attached\nR58M123ABC\tunauthorized usb:1-2 transport_id:4\n"},
	};
	AndroidRun::Run run(Options(), _tools);
	Vector<AndroidDevices::LogLine> lines;
	RunToEnd(run, lines);
	EXPECT_EQ(run.GetStage(), AndroidRun::Stage::Failed);
	EXPECT_EQ(run.GetError(), "device 'R58M123ABC' hasn't authorized this computer. Accept the prompt on the device.");
	EXPECT_EQ(Receipt().find("install"), str::npos);
}

TEST_F(AndroidRunTest, UnresponsiveGameShowsItsReport) {
	const ScopedVariables variables{
		{"ANDROID_ADB_SERVER_PORT", "1"},
		{"SLT_TEST_STAND_IN_RECEIPT", ReceiptPath()},
		{"SLT_TEST_STAND_IN_SAY_devices", "List of devices attached\nemulator-5554\tdevice\n"},
		{"SLT_TEST_STAND_IN_SAY_install", "Performing Streamed Install\nSuccess"},
		{"SLT_TEST_STAND_IN_SAY_start", "Starting: Intent { cmp=com.pocket.game/dev.shalltear.player.PlayerActivity }\nStatus: ok"},
		{"SLT_TEST_STAND_IN_SAY_pidof", "4321"},
		{"SLT_TEST_STAND_IN_SAY_logcat", "11-27 13:45:01.100  4321  4350 I Shalltear: [Game] started\n"
										 "11-27 13:45:06.300  1240  1290 E ActivityManager: ANR in com.pocket.game (com.pocket.game/dev.shalltear.player.PlayerActivity)\n"
										 "11-27 13:45:06.300  1240  1290 E ActivityManager: PID: 4321\n"
										 "11-27 13:45:06.300  1240  1290 E ActivityManager: Reason: Input dispatching timed out\n"
										 "11-27 13:45:09.000  4321  4350 I Shalltear: [Application] game exited with code 0"},
		{"SLT_TEST_STAND_IN_SAY_data_app_anr", "========================================\n2026-11-27 13:45:07 data_app_anr (compressed text, 900 bytes)\nProcess: com.pocket.game\nPID: 4321\n\nSubject: Input dispatching timed out\n\n----- pid 4321 at 2026-11-27 13:45:06.000000000-0800 -----\n\"ShalltearGame\" prio=10 tid=20 Native\n  | sysTid=4350 nice=0 cgrp=top-app\n  native: #00 pc 000000000016fe04  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk (offset c000) (?\?\?) (BuildId: 1a2b)\n  native: #01 pc 00000000005387c0  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk (offset c000) (?\?\?) (BuildId: 1a2b)\n\n----- end 4321 -----\n"},
	};
	AndroidRun::Run run(Options(), _tools);
	Vector<AndroidDevices::LogLine> lines;
	RunToEnd(run, lines);
	EXPECT_EQ(run.GetStage(), AndroidRun::Stage::Done) << run.GetError();
	EXPECT_TRUE(run.HasStoppedResponding());
	auto header = std::find_if(lines.begin(), lines.end(), [](const AndroidDevices::LogLine& line) {
		return line.message == "the game stopped responding on thread 'ShalltearGame': Input dispatching timed out";
	});
	ASSERT_NE(header, lines.end());
	EXPECT_EQ(header->level, LogLevel::Error);
	EXPECT_EQ(header->category, "Crash");
	ASSERT_GE(lines.end() - header, 3);
	EXPECT_NE((header + 1)->message.find("#00 pc 000000000016fe04"), str::npos) << (header + 1)->message;
	EXPECT_NE((header + 2)->message.find("#01 pc 00000000005387c0"), str::npos) << (header + 2)->message;
	EXPECT_NE(Receipt().find("shell dumpsys dropbox --print data_app_anr"), str::npos) << Receipt();
}

TEST_F(AndroidRunTest, LostDeviceEndsTheRun) {
	const ScopedVariables variables{
		{"ANDROID_ADB_SERVER_PORT", "1"},
		{"SLT_TEST_STAND_IN_RECEIPT", ReceiptPath()},
		{"SLT_TEST_STAND_IN_SAY_devices", "List of devices attached\nemulator-5554\tdevice\n"},
		{"SLT_TEST_STAND_IN_SAY_logcat", "11-27 13:45:01.100  4321  4350 I Shalltear: [Game] started"},
		{"SLT_TEST_STAND_IN_EXIT_logcat", "1"},
		{"SLT_TEST_STAND_IN_SAY_pidof", "4321"},
	};
	AndroidRun::Run run(Options(), _tools);
	Vector<AndroidDevices::LogLine> lines;
	RunToEnd(run, lines);
	EXPECT_EQ(run.GetStage(), AndroidRun::Stage::Failed);
	EXPECT_EQ(run.GetError(), "device 'emulator-5554' went away (unplugged?). Run ended.");
	ASSERT_EQ(lines.size(), 1u);
	EXPECT_EQ(lines[0].message, "started");
}

TEST(AndroidDebugTest, StepsAndAttachEntry) {
	const fs::path root = MakeRoot("androiddebug");
	const fs::path server = root / "ndk" / "toolchains" / "llvm" / "prebuilt" / "windows-x86_64" / "lib" / "clang" / "21" / "lib" / "linux" / "x86_64" / "lldb-server";
	fs::create_directories(server.parent_path());
	std::ofstream(server) << "elf";
	fs::create_directories(root / "Game" / "Library" / "Player" / "Phone" / "symbols" / "x86_64");
	AndroidTools tools;
	tools.ndk = (root / "ndk").generic_string();
	tools.adb = "adb";
	EXPECT_EQ(AndroidDebug::FindServer(tools, "x86_64"), server.generic_string());
	EXPECT_TRUE(AndroidDebug::FindServer(tools, "arm64-v8a").empty());

	AndroidDebug::Options options;
	options.serial = "emulator-5554";
	options.package = "com.pocket.game";
	options.abi = "x86_64";
	options.projectPath = (root / "Game").generic_string();
	Vector<str> steps;
	AndroidDebug::MakeSetupSteps(server.generic_string(), options, steps);
	ASSERT_EQ(steps.size(), 3u);
	EXPECT_EQ(steps[0].rfind("push ", 0), 0u) << steps[0];
	EXPECT_NE(steps[0].find("/data/local/tmp/lldb-server"), str::npos) << steps[0];
	EXPECT_EQ(steps[1], "shell run-as \"com.pocket.game\" cp /data/local/tmp/lldb-server lldb-server");
	EXPECT_EQ(steps[2], "shell run-as \"com.pocket.game\" chmod 700 lldb-server");
	const str command = AndroidDebug::MakeServerCommand(tools, options);
	EXPECT_NE(command.find("shell run-as \"com.pocket.game\" ./lldb-server platform --server --listen unix-abstract:///com.pocket.game/debug.socket"), str::npos)
		<< command;

	const str entry = AndroidDebug::RenderAttachConfiguration(options, 4321);
	EXPECT_NE(entry.find("\"type\": \"lldb-dap\""), str::npos) << entry;
	EXPECT_NE(entry.find("\"request\": \"attach\""), str::npos) << entry;
	EXPECT_NE(entry.find("\"ANDROID_SERIAL\": \"emulator-5554\""), str::npos) << entry;
	EXPECT_NE(entry.find("\"platform select remote-android\", \"platform connect unix-abstract-connect:///com.pocket.game/debug.socket\", \"process attach --pid 4321\""),
			  str::npos)
		<< entry;
	EXPECT_NE(entry.find("target.exec-search-paths"), str::npos) << entry;
	EXPECT_NE(entry.find("/Library/Player/Phone/symbols/x86_64"), str::npos) << entry;
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidDevicesTest, ListWithMissingAdbFailsCleanly) {
	AndroidTools tools;
	Vector<AndroidDevices::Device> devices;
	str error;
	EXPECT_FALSE(AndroidDevices::List(tools, devices, error));
	EXPECT_TRUE(devices.empty());
	EXPECT_NE(error.find("adb"), str::npos) << error;
}
