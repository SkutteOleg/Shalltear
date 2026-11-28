#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidCrashes.h"
#include "Android/AndroidDevices.h"
#include "Targets/AndroidTarget.h"

#include <string_view>

namespace Shalltear::AndroidRun {

	struct Options {
		str projectPath;
		// .apk, or .aab installed through an APK set
		str artifact;
		str packageName;
		str activity;
		str serial;
		str arguments;
		str workFolder;
		bool localTesting = false;
	};

	enum class Stage : u8 {
		Idle,
		Install,
		BuildApks,
		InstallApks,
		Start,
		Running,
		Done,
		Failed
	};

	class SHALLTEAR_EDITOR_API Run {
	public:
		Run(Options options, AndroidTools tools);
		~Run();

		Run(const Run&) = delete;
		Run& operator=(const Run&) = delete;

		void Start();
		void Pump();
		void Stop();

		Stage GetStage() const { return _stage; }
		bool IsFinished() const { return _stage == Stage::Done || _stage == Stage::Failed; }
		bool HasStoppedResponding() const { return _stoppedResponding; }
		const str& GetError() const { return _error; }
		const str& GetSerial() const { return _serial; }
		const str& GetPackageName() const { return _options.packageName; }
		bool HasExitCode() const { return _hasExitCode; }
		i32 GetExitCode() const { return _exitCode; }
		str DescribeStage() const;

		// lines read since last call
		u32 TakeLines(Vector<AndroidDevices::LogLine>& out);
	private:
		bool Launch(Stage stage, const str& commandLine);
		bool RunNow(const str& arguments, str& output);
		void Fail(str message);
		void EndLog();
		void ReadLog();
		void CheckGame();
		void AddDump(const AndroidCrashes::Dump& dump, AndroidDevices::LogLine header);
		void AddCrash();
		void PumpReport();

		Options _options;
		AndroidTools _tools;
		Stage _stage = Stage::Idle;
		str _serial;
		str _error;
		ChildProcess _command;
		ChildProcess _log;
		ChildProcess _check;
		Vector<AndroidDevices::LogLine> _lines;
		AndroidCrashes::DumpReader _dumps;
		ChildProcess _report;
		u32 _reportPid = 0;
		u64 _reportTicks = 0;
		u64 _reportFetchTicks = 0;
		bool _reportWanted = false;
		bool _stoppedResponding = false;
		str _apkSet;
		str _logTail;
		bool _hasExitCode = false;
		i32 _exitCode = 0;
		bool _gameSeen = false;
		bool _stopped = false;
		u64 _runningTicks = 0;
		u64 _lastCheckTicks = 0;
	};

	// 1 editor run at a time (lines to Console, Stop from panel)
	SHALLTEAR_EDITOR_API bool Begin(const str& projectPath, const str& profile, const str& artifact, str& error);
	SHALLTEAR_EDITOR_API bool IsRunning();
	SHALLTEAR_EDITOR_API void StopRunning();
	SHALLTEAR_EDITOR_API bool AttachDebugger(str& error);
	SHALLTEAR_EDITOR_API void PumpEditor();
	SHALLTEAR_EDITOR_API void Shutdown();

	SHALLTEAR_EDITOR_API int RunToEnd(Options options, u32 timeoutSeconds);

	SHALLTEAR_EDITOR_API Options MakeOptions(const str& projectPath, const str& profile, const str& artifact);

	SHALLTEAR_EDITOR_API void PushToConsole(const str& projectPath, const AndroidDevices::LogLine& line);

	SHALLTEAR_EDITOR_API const IBuildDeviceRunner& GetDeviceRunner();

} // namespace Shalltear::AndroidRun
