#include "TestsPCH.h"

#if defined(SHALLTEAR_SHARED)

#include "Checkout.h"
#include "ScopedSettingsStore.h"
#include "TestPlatform.h"
#include "Targets/iOSTarget.h"
#include "iOS/iOSDevices.h"

#include "Shalltear/Core/BuildInfo.h"
#include "Shalltear/Core/Config.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/StringHash.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr const char* BUNDLE_ID = "dev.shalltear.ioscsprobe";

	constexpr const char* METER_HEADER = R"(#pragma once

#include "Shalltear.h"

class Meter : public Behavior {
public:
	SLT_REFLECT_COMPONENT(Meter, Behavior)
	SLT_REFLECT_FIELD(reading)
	SLT_REFLECT_FIELD(unit)
	SLT_REFLECT_METHOD(Tick)
	SLT_END_REFLECT()

	void Tick();

	f32 reading = 1.5f;
	str unit = "bar";
	i32 ticks = 0;
protected:
	void OnUpdate() override;
private:
	i32 _frames = 0;
};
)";

	constexpr const char* METER_SOURCE = R"(#include "Meter.h"

SLT_REGISTER_TYPE(Meter)

f32 MeterScale(f32 value, i32 factor) {
	return value * static_cast<f32>(factor);
}
SLT_SCRIPT_EXPORT(MeterScale)

void Meter::Tick() {
	++ticks;
}

void Meter::OnUpdate() {
	if (++_frames == 2) {
		ScriptFunction<i32(i32)> twice = ScriptFunctions::Find<i32(i32)>("iOSMixed.Twice");
		SLT_LOG_INFO("iOSProbe", "SHALLTEAR_IOS_CSHARP_NATIVE reading={} unit={} ticks={} twice={}",
					 reading, unit, ticks, twice.IsBound() ? twice(21) : -1);
	}
}
)";

	constexpr const char* PROBE_SCRIPT = R"(using System;
using System.Collections.Generic;
using System.Globalization;
using Shalltear;

namespace iOSMixed;

public sealed partial class Probe : Behavior {
	public float speed = 1.0f;
	public string label = "unset";
	int _frames;

	[NativeFunction("MeterScale")]
	private static partial float Scale(float value, int factor);

	[ExportToNative("iOSMixed.Twice")]
	internal static int Twice(int value) {
		return value * 2;
	}

	protected override void OnEnable() {
		Meter meter = Owner.GetComponent<Meter>()!;
		meter.Reading += 1f;
		meter.Unit = "psi";
		meter.Tick();
		Log.Info("iOSProbe",
				 "SHALLTEAR_IOS_CSHARP_ENABLED owner=" + Owner.Name +
				 " speed=" + speed.ToString(CultureInfo.InvariantCulture) +
				 " label=" + label +
				 " reading=" + meter.Reading.ToString(CultureInfo.InvariantCulture) +
				 " scaled=" + Scale(2f, 3).ToString(CultureInfo.InvariantCulture));
	}

	protected override void OnUpdate() {
		if (++_frames == 2) {
			bool caught = false;
			try {
				throw new InvalidOperationException("probe");
			} catch (InvalidOperationException) {
				caught = true;
			}
			List<int> items = new() { 1, 2, 3, 4 };
			int sum = 0;
			foreach (int value in items) {
				sum += value;
			}
			Log.Info("iOSProbe", "SHALLTEAR_IOS_CSHARP_TICK frame=" + _frames + " caught=" + (caught ? "true" : "false") + " sum=" + sum);
		}
	}
}
)";

	str Hex(std::string_view name) {
		return std::format("{:016x}", StringHash(name).GetValue());
	}

	str ReadFileBytes(const fs::path& file) {
		std::ifstream stream(file, std::ios::binary);
		return str(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

	str ReadBuildConfig(const fs::path& sdkRoot) {
		const str cache = ReadFileBytes(sdkRoot / "CMakeCache.txt");
		constexpr std::string_view MARKER = "CMAKE_BUILD_TYPE:STRING=";
		const size_t at = cache.find(MARKER);
		if (at == str::npos) {
			return str(ScriptProjectOps::GetActiveConfigName());
		}
		const size_t start = at + MARKER.size();
		const size_t end = cache.find_first_of("\r\n", start);
		const str value = cache.substr(start, (end == str::npos ? cache.size() : end) - start);
		return value.empty() ? str(ScriptProjectOps::GetActiveConfigName()) : value;
	}

	bool HasCSharpStaticLibrary(const fs::path& sdkRoot) {
		std::error_code ec;
		for (const char* rel : {"lib/CSharp.a", "lib/libCSharp.a", "Lib/CSharp.a", "Lib/libCSharp.a"}) {
			if (fs::is_regular_file(sdkRoot / rel, ec)) {
				return true;
			}
		}
		return false;
	}

	str MixedSceneText() {
		const str camera = std::format("{{\"id\": 2, \"type\": \"{}\", \"fields\": {{\"_type\": \"Camera\", \"_enabledSelf\": true}}}}", Hex("Camera"));
		const str meter = std::format("{{\"id\": 4, \"type\": \"{}\", \"fields\": {{\"_type\": \"Meter\", \"_enabledSelf\": true}}}}", Hex("Meter"));
		const str probe = std::format(
			"{{\"id\": 5, \"type\": \"{}\", \"fields\": {{\"_type\": \"iOSMixed.Probe\", \"_enabledSelf\": true, \"speed\": 4.25, \"label\": \"from scene\"}}}}",
			Hex("iOSMixed.Probe"));
		return std::format(
			"{{\n"
			"\t\"_type\": \"Scene\",\n"
			"\t\"formatVersion\": 1,\n"
			"\t\"engineHash\": \"{:016x}\",\n"
			"\t\"name\": \"Main\",\n"
			"\t\"nextLocalId\": 6,\n"
			"\t\"objects\": [\n"
			"\t\t{{\n"
			"\t\t\t\"id\": 1,\n"
			"\t\t\t\"parent\": 0,\n"
			"\t\t\t\"type\": \"{}\",\n"
			"\t\t\t\"fields\": {{\"_type\": \"SceneObject\", \"name\": \"Camera\", \"_activeSelf\": true, "
			"\"_localPosition\": [0, 0, 0], \"_localRotation\": [0, 0, 0, 1], \"_localScale\": [1, 1, 1]}},\n"
			"\t\t\t\"components\": [{}]\n"
			"\t\t}},\n"
			"\t\t{{\n"
			"\t\t\t\"id\": 3,\n"
			"\t\t\t\"parent\": 0,\n"
			"\t\t\t\"type\": \"{}\",\n"
			"\t\t\t\"fields\": {{\"_type\": \"SceneObject\", \"name\": \"Runner\", \"_activeSelf\": true, "
			"\"_localPosition\": [0, 0, 0], \"_localRotation\": [0, 0, 0, 1], \"_localScale\": [1, 1, 1]}},\n"
			"\t\t\t\"components\": [{}, {}]\n"
			"\t\t}}\n"
			"\t]\n"
			"}}\n",
			BuildInfo::GetEngineHash(), Hex("SceneObject"), camera, Hex("SceneObject"), meter, probe);
	}

	str SummarizeRunLog(const str& runLog) {
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		size_t pos = 0;
		while (pos < runLog.size()) {
			const size_t nl = runLog.find('\n', pos);
			const size_t end = nl == str::npos ? runLog.size() : nl;
			if (end > pos) {
				lines.push_back(runLog.substr(pos, end - pos));
			}
			pos = nl == str::npos ? runLog.size() : nl + 1;
		}
		str summary = std::format("log lines={}\n", lines.size());
		for (const str& line : lines) {
			if (line.find("SHALLTEAR_") != str::npos || line.find("[ERROR]") != str::npos || line.find("[FATAL]") != str::npos ||
				line.find("Selected adapter") != str::npos || line.find("player exited") != str::npos) {
				summary += "  " + line + "\n";
			}
		}
		const size_t tailStart = lines.size() > 4 ? lines.size() - 4 : 0;
		summary += "tail:\n";
		for (size_t i = tailStart; i < lines.size(); ++i) {
			summary += "  " + lines[i] + "\n";
		}
		return summary;
	}

	bool RunWithTimeout(const str& command, const str& workingDir, std::chrono::seconds timeout, i32& outExit, str& outLog) {
		ChildProcess child;
		if (!child.Start(command, workingDir)) {
			outExit = -1;
			outLog = "failed to start: " + command;
			return false;
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		const auto deadline = std::chrono::steady_clock::now() + timeout;
		bool finished = false;
		while (!(finished = child.TryFinish(outExit)) && std::chrono::steady_clock::now() < deadline) {
			child.DrainLines(lines);
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		if (!finished) {
			child.Kill();
		}
		child.DrainLines(lines);
		outLog.clear();
		for (const str& line : lines) {
			outLog += line + "\n";
		}
		return finished;
	}

	struct ScopedSimulatorApp {
		str udid;
		str bundleId;

		~ScopedSimulatorApp() {
			if (!udid.empty() && !bundleId.empty()) {
				int ignored = 0;
				TestPlatform::RunCommand("xcrun simctl terminate " + QuoteCommandArgument(udid) + " " + QuoteCommandArgument(bundleId), ignored);
				TestPlatform::RunCommand("xcrun simctl uninstall " + QuoteCommandArgument(udid) + " " + QuoteCommandArgument(bundleId), ignored);
			}
		}
	};

	class iOSCSharpSimulatorTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() /
					("shalltear_ios_cs_sim_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
		}

		void TearDown() override {
			std::error_code ec;
			fs::remove_all(_root, ec);
		}
	};

} // anonymous namespace

TEST_F(iOSCSharpSimulatorTest, BuildsAndRunsMixedNativeAOTApp) {
	if (std::string_view(SLT_TEST_HOST_TARGET) != "MacOS") {
		GTEST_SKIP() << "iOS builds need a macOS host";
	}

	const fs::path editorDir = fs::path(ScriptProjectOps::GetEditorExecutablePath()).parent_path();
	const fs::path editorExe(TestPlatform::FindSiblingEditorExecutable(ScriptProjectOps::GetEditorExecutablePath()));
	std::error_code ec;
	if (!fs::is_regular_file(editorExe, ec)) {
		GTEST_SKIP() << "no editor exe (" << editorExe.generic_string() << ")";
	}
	if (!fs::is_regular_file(editorDir / ("CSharp" SLT_TEST_DLL_SUFFIX), ec)) {
		GTEST_SKIP() << "C# package not built";
	}

	ScopedUserDataDirectory userData(_root / "UserData");
	BuildProfileOps::StaticSDKProbe probe;
	BuildProfileOps::FindStaticSDKRoot(probe, iOSTarget::TripleFor("Simulator"));
	if (probe.root.empty()) {
		GTEST_SKIP() << "no static SDK built for iOS Simulator";
	}
	if (!HasCSharpStaticLibrary(fs::path(probe.root))) {
		GTEST_SKIP() << "no static SDK built for iOS Simulator (missing CSharp)";
	}

	Vector<iOSDevices::Device> devices{GetMemoryResource(MemTag::Editor)};
	str deviceError;
	if (!iOSDevices::ListDevices(devices, deviceError)) {
		GTEST_SKIP() << "no available iOS Simulator: " << deviceError;
	}
	iOSDevices::Device simulator;
	if (!iOSDevices::ChooseDevice(devices, "", true, simulator, deviceError)) {
		GTEST_SKIP() << "no available iOS Simulator: " << deviceError;
	}

	const fs::path project = _root / "iOSMixedDemo";
	fs::create_directories(project / "Assets" / "Scripts");
	fs::create_directories(project / "Assets" / "Scenes");

	Config projectFile;
	projectFile.SetString("Project", "name", "iOSMixedDemo");
	ASSERT_TRUE(projectFile.Save(Path((project / "Project.ini").generic_string())));

	Config settings;
	settings.SetString("Packages", "enabled", "dev.shalltear.csharp");
	ASSERT_TRUE(settings.Save(Path((project / "ProjectSettings.ini").generic_string())));

	const fs::path engineAssets = Checkout::Find("EngineAssets");
	ASSERT_FALSE(engineAssets.empty());
	ScriptProjectOps::ScaffoldOptions scaffold;
	scaffold.moduleName = "iOSMixedDemo";
	scaffold.sdkRoot = ScriptProjectOps::GetSDKRoot();
	scaffold.editorExecutable = editorExe.generic_string();
	scaffold.includeStarterComponent = false;
	ScriptProjectOps::ScaffoldResult scaffolded;
	FileSystem::Mount("engine", Path(engineAssets.generic_string()));
	const bool written = ScriptProjectOps::ScaffoldScriptProject(project.generic_string(), scaffold, scaffolded);
	FileSystem::Unmount("engine");
	ASSERT_TRUE(written);

	std::ofstream(project / "Source" / "Meter.h", std::ios::binary) << METER_HEADER;
	std::ofstream(project / "Source" / "Meter.cpp", std::ios::binary) << METER_SOURCE;
	std::ofstream(project / "Assets" / "Scripts" / "Probe.cs", std::ios::binary) << PROBE_SCRIPT;
	std::ofstream(project / "Assets" / "Scenes" / "Main.scene", std::ios::binary) << MixedSceneText();

	BuildProfile profile;
	profile.name = "Simulator";
	profile.target = str(iOSTarget::Id);
	profile.SetList("scenes", Vector<str>{"Assets/Scenes/Main.scene"});
	profile.SetString("targetSDK", "Simulator");
	profile.SetString("bundleId", BUNDLE_ID);
	profile.SetString("configuration", ReadBuildConfig(fs::path(probe.root)));
	ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Simulator"), profile));

	int buildExit = -1;
	const str buildCmd = QuoteCommandArgument(editorExe.generic_string()) + " --project " + QuoteCommandArgument(project.generic_string()) +
						 " --index --compile --build Simulator";
	const str buildLog = TestPlatform::RunCommand(buildCmd, buildExit);
	ASSERT_EQ(buildExit, 0) << buildLog;
	EXPECT_NE(buildLog.find("staged file(s) have no managed code"), str::npos) << buildLog;

	const fs::path appDir = project / "Builds" / "Simulator" / "iOSMixedDemo.app";
	ASSERT_TRUE(fs::is_directory(appDir, ec)) << buildLog;
	EXPECT_TRUE(fs::is_regular_file(appDir / "Info.plist", ec));
	EXPECT_TRUE(fs::is_regular_file(appDir / "iOSMixedDemo", ec));
	EXPECT_TRUE(fs::is_regular_file(appDir / "Data" / "Content.slpak", ec));
	EXPECT_TRUE(fs::is_regular_file(appDir / "THIRD-PARTY-NOTICES-DotNet.txt", ec));

	// iOS links NativeAOT statically: verify zero dynamic libraries or managed IL files shipped inside the .app
	for (const fs::directory_entry& entry : fs::recursive_directory_iterator(appDir, ec)) {
		if (!entry.is_regular_file(ec)) {
			continue;
		}
		const str ext = entry.path().extension().generic_string();
		EXPECT_NE(ext, ".dylib") << entry.path().generic_string();
		EXPECT_NE(ext, ".dll") << entry.path().generic_string();
		EXPECT_NE(ext, ".pdb") << entry.path().generic_string();
		std::ifstream stream(entry.path(), std::ios::binary);
		char header[2]{};
		if (stream.read(header, 2)) {
			EXPECT_FALSE(header[0] == 'M' && header[1] == 'Z') << entry.path().generic_string();
		}
	}

	int verifyExit = -1;
	const str verifyLog = TestPlatform::RunCommand("codesign --verify --deep --strict " + QuoteCommandArgument(appDir.generic_string()), verifyExit);
	EXPECT_EQ(verifyExit, 0) << verifyLog;

	if (simulator.state != "Booted") {
		int bootExit = -1;
		TestPlatform::RunCommand("xcrun simctl boot " + QuoteCommandArgument(simulator.udid), bootExit);
		i32 statusExit = -1;
		str statusLog;
		ASSERT_TRUE(RunWithTimeout("xcrun simctl bootstatus " + QuoteCommandArgument(simulator.udid) + " -b",
								   _root.generic_string(), std::chrono::seconds(180), statusExit, statusLog))
			<< statusLog;
		ASSERT_EQ(statusExit, 0) << statusLog;
	}

	ScopedSimulatorApp installed{simulator.udid, BUNDLE_ID};
	int termExit = 0;
	TestPlatform::RunCommand("xcrun simctl terminate " + QuoteCommandArgument(simulator.udid) + " " + QuoteCommandArgument(BUNDLE_ID), termExit);

	int installExit = -1;
	const str installLog = TestPlatform::RunCommand(
		"xcrun simctl install " + QuoteCommandArgument(simulator.udid) + " " + QuoteCommandArgument(appDir.generic_string()),
		installExit);
	ASSERT_EQ(installExit, 0) << installLog;

	i32 runExit = -1;
	str runLog;
	const str launchCmd = "xcrun simctl launch --console-pty " + QuoteCommandArgument(simulator.udid) + " " +
						  QuoteCommandArgument(BUNDLE_ID) + " --frames 5";
	const bool finished = RunWithTimeout(launchCmd, _root.generic_string(), std::chrono::seconds(180), runExit, runLog);
	ASSERT_TRUE(finished) << "iOS Simulator launch timed out:\n"
						  << runLog;
	const str diag = SummarizeRunLog(runLog);
	EXPECT_EQ(runExit, 0) << diag << "\n"
						  << runLog;
	EXPECT_NE(runLog.find("SHALLTEAR_IOS_EXIT=0"), str::npos) << diag << "\n"
															  << runLog;
	EXPECT_NE(runLog.find("SHALLTEAR_IOS_CSHARP_ENABLED owner=Runner speed=4.25 label=from scene reading=2.5 scaled=6"), str::npos)
		<< diag << "\n"
		<< runLog;
	EXPECT_NE(runLog.find("SHALLTEAR_IOS_CSHARP_NATIVE reading=2.5 unit=psi ticks=1 twice=42"), str::npos) << diag << "\n"
																										   << runLog;
	EXPECT_NE(runLog.find("SHALLTEAR_IOS_CSHARP_TICK frame=2 caught=true sum=10"), str::npos) << diag << "\n"
																							  << runLog;
	EXPECT_EQ(runLog.find("[ERROR]"), str::npos) << diag << "\n"
												 << runLog;
}

#endif
