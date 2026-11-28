#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidDevices.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidCrashes {

	struct Frame {
		u32 index = 0;
		u64 pc = 0;
		str path;
		// library's file name (after '!' inside an APK)
		str library;
		str symbol;
		str buildId;
		str raw;
	};

	// crash dump frame, or an ANR trace's "native:" one
	SHALLTEAR_EDITOR_API bool ParseFrame(std::string_view text, Frame& out);

	struct Dump {
		u32 pid = 0;
		u32 tid = 0;
		str thread;
		str process;
		str signal;
		str abortMessage;
		str reason;
		Vector<Frame> frames;
	};

	// native crash dump, read line by line from the DEBUG tag
	class SHALLTEAR_EDITOR_API DumpReader {
	public:
		explicit DumpReader(str package) : _package(std::move(package)) {}

		// true when the line ended a dump of the package (Take it)
		bool Feed(std::string_view message);
		bool Finish();
		Dump Take();
	private:
		void Begin();
		bool End();

		str _package;
		Dump _dump;
		Dump _ready;
		bool _reading = false;
		bool _inFrames = false;
	};

	struct Symbols {
		// build id, unstripped library
		HashMap<str, str> libraries;
	};

	// <root>/**/*.so with a build id, the stage step's unstripped copies
	SHALLTEAR_EDITOR_API void IndexSymbols(const str& root, Symbols& out);

	struct Resolved {
		str function;
		str file;
		u32 line = 0;
	};

	// llvm-symbolizer's 2-line answers per address
	SHALLTEAR_EDITOR_API void ParseSymbolizerOutput(std::string_view output, Vector<Resolved>& out);

	SHALLTEAR_EDITOR_API bool Symbolize(const str& symbolizer, const str& library, std::span<const u64> addresses, Vector<Resolved>& out, str& error);

	// llvm-symbolizer next to the build's C++ compiler
	SHALLTEAR_EDITOR_API str FindSymbolizer(const str& sdkRoot);

	struct Row {
		str text;
		str file;
		u32 line = 0;
	};

	SHALLTEAR_EDITOR_API void Describe(const Dump& dump, const Symbols& symbols, const str& symbolizer, Vector<Row>& out);

	SHALLTEAR_EDITOR_API bool IsNotRespondingLine(std::string_view message, std::string_view package);

	// dumpsys dropbox --print data_app_anr output
	SHALLTEAR_EDITOR_API bool ReadNotRespondingReport(std::string_view text, std::string_view package, u32 pid, Dump& out);

} // namespace Shalltear::AndroidCrashes
