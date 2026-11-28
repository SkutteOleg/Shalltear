#include "Android/AndroidRun.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Time.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/EditorConsole.h"

#include "EditorConfig.h"
#include "Android/AndroidBundle.h"
#include "Android/AndroidDebug.h"
#include "Android/AndroidManifest.h"
#include "Android/AndroidSigning.h"

#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <thread>

namespace Shalltear::AndroidRun {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 QUICK_SECONDS = 15;
		constexpr f64 CHECK_EVERY_SECONDS = 2.0;
		constexpr f64 START_GRACE_SECONDS = 15.0;
		constexpr f64 REPORT_WAIT_SECONDS = 20.0;
		constexpr size_t MAX_SHOWN_OUTPUT = 400;

		f64 SecondsSince(u64 ticks) {
			return static_cast<f64>(Time::GetTicks() - ticks) / static_cast<f64>(Time::GetTicksPerSecond());
		}

		str Joined(const Vector<str>& lines) {
			str out;
			for (const str& line : lines) {
				out += (out.empty() ? "" : "\n") + line;
			}
			return out;
		}

		str Shortened(const str& output) {
			return output.size() <= MAX_SHOWN_OUTPUT ? output : "..." + output.substr(output.size() - MAX_SHOWN_OUTPUT);
		}

		str Trimmed(const str& text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			const size_t end = text.find_last_not_of(" \t\r\n");
			return begin == str::npos ? str() : text.substr(begin, end - begin + 1);
		}

		bool WaitFor(ChildProcess& child, i32& exitCode, u32 seconds) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
			while (!child.TryFinish(exitCode)) {
				if (std::chrono::steady_clock::now() > deadline) {
					child.Kill();
					return false;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return true;
		}

		std::string_view NameOf(Stage stage) {
			switch (stage) {
			case Stage::Install:
				return "adb install";
			case Stage::BuildApks:
				return "bundletool build-apks";
			case Stage::InstallApks:
				return "bundletool install-apks";
			case Stage::Start:
				return "am start";
			default:
				return "the run";
			}
		}

		std::unique_ptr<Run> _run;
		str _runProject;
		str _runAbi;
		std::unique_ptr<AndroidDebug::Session> _debugger;
		bool _stageRegistered = false;
		const char OWNER = 0;

		void PumpStage(const FrameStageArgs&, void*) {
			PumpEditor();
		}

		void Print(const AndroidDevices::LogLine& line) {
			const str category = line.category.empty() ? line.tag : line.category;
			const str text = line.file.empty() ? line.message
							 : line.line == 0  ? std::format("{} ({})", line.message, line.file)
											   : std::format("{} ({}:{})", line.message, line.file, line.line);
			LogManager::Dispatch(line.level, category.c_str(), __FILE__, __LINE__, __func__, "{}", text);
		}

		class DeviceRunner final : public IBuildDeviceRunner {
		public:
			bool ListDevices(Vector<BuildDevice>& out, str& outMessage) const override {
				out.clear();
				outMessage.clear();
				Vector<AndroidDevices::Device> devices{GetMemoryResource(MemTag::Editor)};
				if (!AndroidDevices::List(AndroidTools::Locate(), devices, outMessage)) {
					return false;
				}
				for (const AndroidDevices::Device& device : devices) {
					out.push_back(BuildDevice{device.serial, AndroidDevices::DescribeDevice(device), device.state == AndroidDevices::DeviceState::Ready});
				}
				if (out.empty()) {
					outMessage = str(AndroidDevices::NoDeviceMessage);
				}
				return true;
			}

			str GetChosenDevice() const override { return EditorConfig::ReadAndroidPreferences().device; }

			void ChooseDevice(std::string_view serial) const override {
				EditorConfig::AndroidPreferences preferences = EditorConfig::ReadAndroidPreferences();
				preferences.device = str(serial);
				EditorConfig::WriteAndroidPreferences(preferences);
			}

			bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError) const override {
				return AndroidRun::Begin(projectPath, profile, artifact, outError);
			}

			bool IsRunning() const override { return AndroidRun::IsRunning(); }

			void Stop() const override { StopRunning(); }

			bool AttachDebugger(str& outError) const override { return AndroidRun::AttachDebugger(outError); }

			int RunToEnd(const str& projectPath, const str& profile, const str& artifact, const str& serial, u32 frames) const override {
				Options options = MakeOptions(projectPath, profile, artifact);
				if (!serial.empty()) {
					options.serial = serial;
				}
				if (frames > 0) {
					options.arguments += (options.arguments.empty() ? "" : " ") + std::format("--frames {}", frames);
				}
				SLT_LOG_INFO("Build", "running '{}' on {}", profile, options.serial.empty() ? str("the connected device") : options.serial);
				return AndroidRun::RunToEnd(std::move(options), 0);
			}
		};

		const DeviceRunner _DeviceRunner{};

	} // anonymous namespace

	Run::Run(Options options, AndroidTools tools)
		: _options(std::move(options)), _tools(std::move(tools)), _lines(GetMemoryResource(MemTag::Editor)), _dumps(_options.packageName) {}

	Run::~Run() {
		EndLog();
		_command.Kill();
	}

	bool Run::Launch(Stage stage, const str& commandLine) {
		_stage = stage;
		const str directory = fs::path{_tools.adb}.parent_path().generic_string();
		if (!_command.Start(commandLine, directory)) {
			Fail(std::format("{} couldn't be started", NameOf(stage)));
			return false;
		}
		return true;
	}

	bool Run::RunNow(const str& arguments, str& output) {
		return AndroidDevices::RunAdb(_tools, "-s " + QuoteCommandArgument(_serial) + " " + arguments, output, QUICK_SECONDS);
	}

	void Run::Fail(str message) {
		_error = std::move(message);
		_stage = Stage::Failed;
		EndLog();
	}

	void Run::EndLog() {
		if (_log.IsRunning()) {
			ReadLog();
			_log.Kill();
		}
		_check.Kill();
		_report.Kill();
		if (_dumps.Finish()) {
			AddCrash();
		}
	}

	void Run::AddCrash() {
		const AndroidCrashes::Dump dump = _dumps.Take();
		AndroidDevices::LogLine header;
		header.level = LogLevel::Fatal;
		header.tag = "DEBUG";
		header.category = "Crash";
		header.message = std::format("the game crashed on thread '{}': {}", dump.thread, dump.signal);
		if (!dump.abortMessage.empty()) {
			header.message += " (" + dump.abortMessage + ")";
		}
		AddDump(dump, std::move(header));
	}

	void Run::AddDump(const AndroidCrashes::Dump& dump, AndroidDevices::LogLine header) {
		AndroidCrashes::Symbols symbols;
		AndroidCrashes::IndexSymbols(_options.projectPath + "/Library/Player", symbols);
		Vector<AndroidCrashes::Row> rows{GetMemoryResource(MemTag::Editor)};
		AndroidCrashes::Describe(dump, symbols, AndroidCrashes::FindSymbolizer({}), rows);
		header.pid = dump.pid;
		const str tag = header.tag;
		const str category = header.category;
		_lines.push_back(std::move(header));
		for (AndroidCrashes::Row& row : rows) {
			AndroidDevices::LogLine line;
			line.level = LogLevel::Error;
			line.tag = tag;
			line.category = category;
			line.pid = dump.pid;
			line.message = std::move(row.text);
			line.file = std::move(row.file);
			line.line = row.line;
			_lines.push_back(std::move(line));
		}
	}

	str Run::DescribeStage() const {
		switch (_stage) {
		case Stage::Install:
		case Stage::BuildApks:
		case Stage::InstallApks:
			return std::format("installing on {}", _serial);
		case Stage::Start:
			return std::format("starting on {}", _serial);
		case Stage::Running:
			return std::format("running on {}", _serial);
		case Stage::Done:
			return _hasExitCode ? std::format("exited with code {}", _exitCode) : str("stopped");
		case Stage::Failed:
			return _error;
		default:
			return {};
		}
	}

	void Run::Start() {
		Vector<AndroidDevices::Device> devices{GetMemoryResource(MemTag::Editor)};
		str error;
		if (!AndroidDevices::List(_tools, devices, error)) {
			Fail(error);
			return;
		}
		AndroidDevices::Device device;
		if (!AndroidDevices::ChooseDevice(devices, _options.serial, device, error)) {
			Fail(error);
			return;
		}
		_serial = device.serial;
		if (!_options.artifact.ends_with(".aab")) {
			Launch(Stage::Install, AndroidDevices::MakeAdb(_tools, _serial) + " install -r " + QuoteCommandArgument(_options.artifact));
			return;
		}
		const AndroidSigning::Key key = AndroidSigning::MakeDebugKey(AndroidSigning::GetDebugKeystorePath());
		const AndroidSigning::Command create = AndroidSigning::MakeDebugKeystoreCommand(_tools, key);
		if (!create.commandLine.empty()) {
			std::error_code ec;
			fs::create_directories(fs::path{key.keystore}.parent_path(), ec);
			ChildProcess keytool;
			i32 exitCode = -1;
			if (!keytool.Start(create.commandLine, _options.projectPath, create.variables) || !WaitFor(keytool, exitCode, QUICK_SECONDS) || exitCode != 0) {
				Fail("keytool couldn't make this machine's debug key for the APK set");
				return;
			}
		}
		std::error_code ec;
		fs::create_directories(fs::path{_options.workFolder}, ec);
		_apkSet = _options.workFolder + "/install.apks";
		Launch(Stage::BuildApks, AndroidBundle::MakeBuildApksCommand(_tools, {_options.artifact, _apkSet, {}, _serial, _options.localTesting}, key));
	}

	void Run::Pump() {
		switch (_stage) {
		case Stage::Install:
		case Stage::BuildApks:
		case Stage::InstallApks:
		case Stage::Start: {
			i32 exitCode = 0;
			if (!_command.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_command.DrainLines(lines);
			const str output = Joined(lines);
			const bool refused = exitCode != 0 || (_stage == Stage::Start && output.find("Error:") != str::npos) ||
								 (_stage == Stage::Install && output.find("Failure [") != str::npos);
			if (refused) {
				const str why = AndroidDevices::DescribeFailure(output, _serial);
				Fail(why.empty() ? std::format("{} failed (exit code {}): {}", NameOf(_stage), exitCode, Shortened(output)) : why);
				return;
			}
			if (_stage == Stage::BuildApks) {
				Launch(Stage::InstallApks, AndroidBundle::MakeInstallApksCommand(_tools, _apkSet, _serial));
				return;
			}
			if (_stage != Stage::Start) {
				str clock;
				str since;
				if (RunNow("shell date +%s", clock) && !Trimmed(clock).empty()) {
					since = Trimmed(clock) + ".000";
				}
				str stopped;
				RunNow(std::format("shell am force-stop {}", QuoteCommandArgument(_options.packageName)), stopped);
				const str directory = fs::path{_tools.adb}.parent_path().generic_string();
				if (!_log.Start(AndroidDevices::MakeLogCommand(_tools, _serial, since), directory)) {
					Fail("adb logcat couldn't be started");
					return;
				}
				Launch(Stage::Start, AndroidDevices::MakeStartCommand(_tools, _serial, _options.packageName, _options.activity, _options.arguments));
				return;
			}
			_stage = Stage::Running;
			_runningTicks = Time::GetTicks();
			_lastCheckTicks = _runningTicks;
			return;
		}
		case Stage::Running:
			ReadLog();
			if (_stage == Stage::Running) {
				PumpReport();
				CheckGame();
			}
			return;
		default:
			if (_log.IsRunning()) {
				ReadLog();
			}
			return;
		}
	}

	void Run::ReadLog() {
		i32 logExit = 0;
		const bool ended = _stage == Stage::Running && !_hasExitCode && _log.TryFinish(logExit);
		Vector<str> raw{GetMemoryResource(MemTag::Editor)};
		_log.DrainLines(raw);
		for (const str& text : raw) {
			AndroidDevices::LogLine line;
			if (!AndroidDevices::ParseLogLine(text, line)) {
				if (!text.empty() && !text.starts_with("---------")) {
					_logTail = text;
				}
				continue;
			}
			if (line.tag == "ActivityManager") {
				if (AndroidCrashes::IsNotRespondingLine(line.message, _options.packageName)) {
					_reportWanted = true;
					_reportPid = 0;
					_reportTicks = Time::GetTicks();
					_reportFetchTicks = 0;
				} else if (_reportWanted && _reportPid == 0 && line.message.starts_with("PID: ")) {
					const std::string_view digits = std::string_view(line.message).substr(5);
					std::from_chars(digits.data(), digits.data() + digits.size(), _reportPid);
				}
				continue;
			}
			if (line.tag == "DEBUG") {
				if (_dumps.Feed(line.message)) {
					AddCrash();
				}
				continue;
			}
			i32 code = 0;
			if (!_hasExitCode && AndroidDevices::ParseExitLine(line, code)) {
				_hasExitCode = true;
				_exitCode = code;
			}
			_lines.push_back(std::move(line));
		}
		if (_stage != Stage::Running) {
			return;
		}
		if (_hasExitCode) {
			if (_reportWanted) {
				return;
			}
			_stage = Stage::Done;
			_log.Kill();
			_check.Kill();
			return;
		}
		if (!ended) {
			return;
		}
		if (_stopped) {
			_stage = Stage::Done;
			return;
		}
		Fail(_logTail.empty() ? std::format("device '{}' went away (unplugged?). Run ended.", _serial)
							  : std::format("device '{}' went away (unplugged?). Run ended: {}", _serial, _logTail));
	}

	void Run::PumpReport() {
		if (!_reportWanted) {
			return;
		}
		if (_report.IsRunning()) {
			i32 exitCode = 0;
			if (!_report.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_report.DrainLines(lines);
			AndroidCrashes::Dump dump;
			if (exitCode == 0 && AndroidCrashes::ReadNotRespondingReport(Joined(lines), _options.packageName, _reportPid, dump)) {
				_reportWanted = false;
				AndroidDevices::LogLine header;
				header.level = LogLevel::Error;
				header.tag = "ActivityManager";
				header.category = "Crash";
				header.message = dump.reason.empty() ? std::format("the game stopped responding on thread '{}'", dump.thread)
													 : std::format("the game stopped responding on thread '{}': {}", dump.thread, dump.reason);
				AddDump(dump, std::move(header));
				_stoppedResponding = true;
				return;
			}
		}
		if (SecondsSince(_reportTicks) > REPORT_WAIT_SECONDS) {
			_reportWanted = false;
			AndroidDevices::LogLine line;
			line.level = LogLevel::Error;
			line.tag = "ActivityManager";
			line.category = "Crash";
			line.message = "the game stopped responding (no report from the device)";
			_lines.push_back(std::move(line));
			_stoppedResponding = true;
			return;
		}
		if (SecondsSince(_reportFetchTicks) < CHECK_EVERY_SECONDS) {
			return;
		}
		_reportFetchTicks = Time::GetTicks();
		const str directory = fs::path{_tools.adb}.parent_path().generic_string();
		_report.Start(AndroidDevices::MakeAdb(_tools, _serial) + " shell dumpsys dropbox --print data_app_anr", directory);
	}

	void Run::CheckGame() {
		if (_check.IsRunning()) {
			i32 exitCode = 0;
			if (!_check.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_check.DrainLines(lines);
			const bool alive = exitCode == 0 && !Trimmed(Joined(lines)).empty();
			if (alive) {
				_gameSeen = true;
			} else if (_gameSeen || SecondsSince(_runningTicks) > START_GRACE_SECONDS) {
				ReadLog();
				if (_stage == Stage::Running && !_hasExitCode && !_reportWanted) {
					Fail("the game ended with no exit line (a crash? its last lines are above).");
				}
			}
			return;
		}
		if (SecondsSince(_lastCheckTicks) < CHECK_EVERY_SECONDS) {
			return;
		}
		_lastCheckTicks = Time::GetTicks();
		const str directory = fs::path{_tools.adb}.parent_path().generic_string();
		_check.Start(std::format("{} shell pidof {}", AndroidDevices::MakeAdb(_tools, _serial), QuoteCommandArgument(_options.packageName)), directory);
	}

	void Run::Stop() {
		if (IsFinished()) {
			return;
		}
		_stopped = true;
		_command.Kill();
		if (!_serial.empty()) {
			str output;
			RunNow(std::format("shell am force-stop {}", QuoteCommandArgument(_options.packageName)), output);
		}
		EndLog();
		_stage = Stage::Done;
	}

	u32 Run::TakeLines(Vector<AndroidDevices::LogLine>& out) {
		const u32 count = static_cast<u32>(_lines.size());
		for (AndroidDevices::LogLine& line : _lines) {
			out.push_back(std::move(line));
		}
		_lines.clear();
		return count;
	}

	Options MakeOptions(const str& projectPath, const str& profile, const str& artifact) {
		Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
		BuildTargetRegistry::GetSchemaFor(AndroidTarget::Id, schema);
		ResolvedProfile resolved;
		BuildProfileOps::ResolveProfile(projectPath, profile, schema, resolved);
		Options options;
		options.projectPath = projectPath;
		options.artifact = artifact;
		options.packageName = AndroidTarget::ResolvePackageName(projectPath, resolved);
		if (const ResolvedSetting* arguments = resolved.Find("launchArguments")) {
			options.arguments = arguments->value;
		}
		const ResolvedSetting* split = resolved.Find("splitContent");
		options.localTesting = split && split->value == "true";
		options.serial = EditorConfig::ReadAndroidPreferences().device;
		options.workFolder = projectPath + "/Library/Player/" + profile + "/run";
		options.activity = AndroidManifest::FindLauncherActivity(
			FileSystem::ReadTextFile(Path(projectPath + "/Library/Player/" + profile + "/apk/AndroidManifest.xml"), MemTag::Editor));
		return options;
	}

	void PushToConsole(const str& projectPath, const AndroidDevices::LogLine& line) {
		ConsoleOrigin origin;
		origin.file = AndroidDevices::ResolveOrigin(projectPath, line.file);
		origin.line = origin.file.empty() ? 0 : line.line;
		const str category = line.category.empty() ? line.tag : line.category;
		EditorConsole::Push(line.level, category, line.message, origin);
	}

	bool Begin(const str& projectPath, const str& profile, const str& artifact, str& error) {
		if (_run && !_run->IsFinished()) {
			error = std::format("a game is running on device '{}'. Stop it.", _run->GetSerial());
			return false;
		}
		_run = std::make_unique<Run>(MakeOptions(projectPath, profile, artifact), AndroidTools::Locate());
		_runProject = projectPath;
		Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
		BuildTargetRegistry::GetSchemaFor(AndroidTarget::Id, schema);
		ResolvedProfile resolved;
		BuildProfileOps::ResolveProfile(projectPath, profile, schema, resolved);
		const ResolvedSetting* architecture = resolved.Find("architecture");
		_runAbi = architecture && !architecture->value.empty() ? architecture->value : str("arm64-v8a");
		_run->Start();
		if (!_stageRegistered) {
			_stageRegistered = FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &PumpStage, nullptr, &OWNER);
		}
		PumpEditor();
		return true;
	}

	bool IsRunning() {
		return _run && !_run->IsFinished();
	}

	void StopRunning() {
		if (_debugger) {
			_debugger->Stop();
			_debugger.reset();
		}
		if (_run) {
			_run->Stop();
			PumpEditor();
		}
	}

	bool AttachDebugger(str& error) {
		if (!IsRunning() || _run->GetStage() != Stage::Running) {
			error = "no game is running on a device. Start one with Build And Run.";
			return false;
		}
		AndroidDebug::Options options;
		options.serial = _run->GetSerial();
		options.package = _run->GetPackageName();
		options.abi = _runAbi;
		options.projectPath = _runProject;
		_debugger = std::make_unique<AndroidDebug::Session>();
		if (!_debugger->Start(AndroidTools::Locate(), std::move(options), error)) {
			_debugger.reset();
			return false;
		}
		return true;
	}

	void PumpEditor() {
		if (!_run) {
			return;
		}
		_run->Pump();
		Vector<AndroidDevices::LogLine> lines{GetMemoryResource(MemTag::Editor)};
		_run->TakeLines(lines);
		for (const AndroidDevices::LogLine& line : lines) {
			PushToConsole(_runProject, line);
		}
		if (!_run->IsFinished()) {
			return;
		}
		if (_run->GetStage() == Stage::Failed) {
			SLT_LOG_ERROR("Android", "{}", _run->GetError());
		} else if (_run->HasExitCode()) {
			SLT_LOG_INFO("Android", "the game on '{}' exited with code {}", _run->GetSerial(), _run->GetExitCode());
		} else {
			SLT_LOG_INFO("Android", "the game on '{}' was stopped", _run->GetSerial());
		}
		_run.reset();
	}

	void Shutdown() {
		_debugger.reset();
		_run.reset();
		if (_stageRegistered) {
			FrameStages::UnregisterOwnedBy(&OWNER);
			_stageRegistered = false;
		}
	}

	int RunToEnd(Options options, u32 timeoutSeconds) {
		Run run(std::move(options), AndroidTools::Locate());
		run.Start();
		const u64 started = Time::GetTicks();
		Vector<AndroidDevices::LogLine> lines{GetMemoryResource(MemTag::Editor)};
		str stage;
		while (true) {
			run.Pump();
			lines.clear();
			run.TakeLines(lines);
			for (const AndroidDevices::LogLine& line : lines) {
				Print(line);
			}
			if (run.IsFinished()) {
				break;
			}
			if (run.HasStoppedResponding()) {
				run.Stop();
				SLT_LOG_ERROR("Android", "the game stopped responding (report above). Run ended.");
				return 1;
			}
			if (const str now = run.DescribeStage(); now != stage) {
				stage = now;
				SLT_LOG_INFO("Android", "{}", stage);
			}
			if (timeoutSeconds > 0 && SecondsSince(started) > timeoutSeconds) {
				run.Stop();
				SLT_LOG_ERROR("Android", "the game ran past {} s and was stopped", timeoutSeconds);
				return 1;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		if (!run.HasExitCode()) {
			SLT_LOG_ERROR("Android", "{}", run.GetError().empty() ? str("the game ended with no exit line") : run.GetError());
			return 1;
		}
		SLT_LOG_INFO("Android", "the game on '{}' exited with code {}", run.GetSerial(), run.GetExitCode());
		return run.GetExitCode();
	}

	const IBuildDeviceRunner& GetDeviceRunner() {
		return _DeviceRunner;
	}

} // namespace Shalltear::AndroidRun
