#include "CompilerOutputSink.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/EditorConsole.h"

#include "Shalltear/Editor/ChildProcess.h"

#include <format>

namespace Shalltear {

	namespace {

		constexpr size_t MAX_TAIL_LINES = 40;

		LogLevel ToLogLevel(CompilerDiagnosticSeverity severity) {
			switch (severity) {
			case CompilerDiagnosticSeverity::Error:
				return LogLevel::Error;
			case CompilerDiagnosticSeverity::Warning:
				return LogLevel::Warn;
			default:
				return LogLevel::Info;
			}
		}

	} // anonymous namespace

	CompilerOutputSink::CompilerOutputSink(const char* consoleCategory, Vector<CompilerDiagnostic>& diagnostics,
										   u32& errorCount, u32& warningCount)
		: _category(consoleCategory), _diagnostics(diagnostics), _errorCount(errorCount), _warningCount(warningCount),
		  _pending(GetMemoryResource(MemTag::Editor)), _tail(GetMemoryResource(MemTag::Editor)) {}

	void CompilerOutputSink::Consume(ChildProcess& process) {
		_pending.clear();
		process.DrainLines(_pending);

		for (const str& line : _pending) {
			if (_open && CompilerDiagnosticParser::AppendContinuation(*_open, line)) {
				continue;
			}
			PublishOpen();

			CompilerDiagnostic diagnostic;
			if (!CompilerDiagnosticParser::ParseDiagnosticLine(line, diagnostic)) {
				SLT_LOG_TRACE(_category, "{}", line);
				Remember(line);
				continue;
			}
			if (diagnostic.hasBody) {
				_open = std::move(diagnostic);
				continue;
			}
			Publish(diagnostic);
		}

		if (!process.IsRunning()) {
			PublishOpen();
		}
	}

	void CompilerOutputSink::PublishOpen() {
		if (_open) {
			Publish(*_open);
			_open.reset();
		}
	}

	void CompilerOutputSink::Remember(const str& line) {
		if (line.empty()) {
			return;
		}
		if (_tail.size() >= MAX_TAIL_LINES) {
			_tail.erase(_tail.begin());
		}
		_tail.push_back(line);
	}

	void CompilerOutputSink::BeginCommand() {
		_tail.clear();
		_parsed = 0;
	}

	void CompilerOutputSink::SetConsoleRun(u64 run) {
		_run = run;
	}

	void CompilerOutputSink::PublishTail() {
		if (_parsed != 0 || _tail.empty()) {
			return;
		}
		Report(LogLevel::Info, "its output ended with:", {});
		for (const str& line : _tail) {
			Report(LogLevel::Info, "  " + line, {});
		}
		_tail.clear();
	}

	void CompilerOutputSink::Publish(const CompilerDiagnostic& diagnostic) {
		++_parsed;
		if (diagnostic.severity == CompilerDiagnosticSeverity::Error) {
			++_errorCount;
		} else if (diagnostic.severity == CompilerDiagnosticSeverity::Warning) {
			++_warningCount;
		}
		_diagnostics.push_back(diagnostic);

		ConsoleOrigin origin;
		origin.file = diagnostic.file;
		origin.line = diagnostic.line;
		origin.column = diagnostic.column;

		str where = diagnostic.column != 0 ? std::format("{}:{}:{}", diagnostic.file, diagnostic.line, diagnostic.column)
										   : std::format("{}:{}", diagnostic.file, diagnostic.line);
		str message = diagnostic.file.empty() ? diagnostic.message : std::format("{}: {}", where, diagnostic.message);
		Report(ToLogLevel(diagnostic.severity), message, origin);
	}

	void CompilerOutputSink::Report(LogLevel level, const str& message, const ConsoleOrigin& origin) {
		if (EditorConsole::IsInitialized()) {
			EditorConsole::Push(level, _category, message, origin, _run);
			return;
		}
		// no console in a batch build (its log is the output)
		switch (level) {
		case LogLevel::Error:
			SLT_LOG_ERROR(_category, "{}", message);
			break;
		case LogLevel::Warn:
			SLT_LOG_WARN(_category, "{}", message);
			break;
		default:
			SLT_LOG_INFO(_category, "{}", message);
			break;
		}
	}

	void CompilerOutputSink::CountError() {
		++_errorCount;
	}

	void CompilerOutputSink::ReportUnparsedFailure(std::string_view what, i32 exitCode) {
		if (_errorCount != 0) {
			return;
		}
		PublishTail();
		Report(LogLevel::Error, std::format("{} failed with exit code {} without parsed diagnostics. See the output above", what, exitCode), {});
		++_errorCount;
	}

} // namespace Shalltear
