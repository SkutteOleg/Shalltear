#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/EditorConsole.h"

#include <optional>
#include <string_view>

namespace Shalltear {

	class ChildProcess;

	class CompilerOutputSink {
	public:
		CompilerOutputSink(const char* consoleCategory, Vector<CompilerDiagnostic>& diagnostics,
						   u32& errorCount, u32& warningCount);

		void Consume(ChildProcess& process);

		void CountError();

		void BeginCommand();

		void SetConsoleRun(u64 run);

		// a failed command's last unparsed lines, logged when it had no diagnostic
		void PublishTail();

		void ReportUnparsedFailure(std::string_view what, i32 exitCode);
	private:
		void Publish(const CompilerDiagnostic& diagnostic);
		void Report(LogLevel level, const str& message, const ConsoleOrigin& origin);
		void PublishOpen();
		void Remember(const str& line);

		const char* _category;
		Vector<CompilerDiagnostic>& _diagnostics;
		u32& _errorCount;
		u32& _warningCount;
		Vector<str> _pending;
		Vector<str> _tail;
		u32 _parsed = 0;
		u64 _run = 0;
		std::optional<CompilerDiagnostic> _open;
	};

} // namespace Shalltear
