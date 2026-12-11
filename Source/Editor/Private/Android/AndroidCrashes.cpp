#include "Android/AndroidCrashes.h"

#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "Platform/EditorPlatform.h"
#include "Android/AndroidLibraryReader.h"

#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <thread>

namespace Shalltear::AndroidCrashes {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 SYMBOLIZER_SECONDS = 60;

		std::string_view Trimmed(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t end = text.find_last_not_of(" \t\r\n");
			return text.substr(begin, end - begin + 1);
		}

		bool ReadNumber(std::string_view& rest, u64& out, int base) {
			const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), out, base);
			if (result.ec != std::errc{} || result.ptr == rest.data()) {
				return false;
			}
			rest.remove_prefix(static_cast<size_t>(result.ptr - rest.data()));
			return true;
		}

		str Between(std::string_view text, std::string_view open, std::string_view close) {
			const size_t begin = text.find(open);
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t from = begin + open.size();
			const size_t end = close.empty() ? text.size() : text.find(close, from);
			return end == std::string_view::npos ? str() : str(Trimmed(text.substr(from, end - from)));
		}

		// must match game thread name in AndroidJava.cpp
		constexpr std::string_view GameThread = "ShalltearGame";

		void SplitLines(std::string_view text, Vector<std::string_view>& out) {
			size_t at = 0;
			while (at < text.size()) {
				const size_t end = std::min(text.find('\n', at), text.size());
				std::string_view line = text.substr(at, end - at);
				if (!line.empty() && line.back() == '\r') {
					line.remove_suffix(1);
				}
				out.push_back(line);
				at = end + 1;
			}
		}

		bool ReadReportEntry(std::span<const std::string_view> lines, std::string_view package, u32 pid, Dump& out) {
			out = Dump{};
			for (std::string_view line : lines) {
				if (out.process.empty() && line.starts_with("Process: ")) {
					out.process = str(Trimmed(line.substr(9)));
				} else if (out.pid == 0 && line.starts_with("PID: ")) {
					std::string_view rest = line.substr(5);
					u64 value = 0;
					if (ReadNumber(rest, value, 10)) {
						out.pid = static_cast<u32>(value);
					}
				} else if (out.reason.empty() && line.starts_with("Subject: ")) {
					out.reason = str(Trimmed(line.substr(9)));
				}
			}
			if (out.process != package || out.pid == 0 || (pid != 0 && out.pid != pid)) {
				return false;
			}
			// entry has other processes' threads too (system_server's)
			const str opening = std::format("----- pid {} at ", out.pid);
			const str closing = std::format("----- end {} -----", out.pid);
			size_t first = 0;
			while (first < lines.size() && !lines[first].starts_with(opening)) {
				++first;
			}
			size_t last = first;
			while (last < lines.size() && lines[last] != closing) {
				++last;
			}
			lines = lines.subspan(first, last - first);
			size_t picked = lines.size();
			for (size_t index = 0; index < lines.size(); ++index) {
				const std::string_view line = lines[index];
				const size_t close = line.starts_with('"') ? line.find('"', 1) : std::string_view::npos;
				if (close == std::string_view::npos) {
					continue;
				}
				const std::string_view name = line.substr(1, close - 1);
				if (name == GameThread) {
					picked = index;
					break;
				}
				if (name == "main" && picked == lines.size()) {
					picked = index;
				}
			}
			if (picked == lines.size()) {
				return false;
			}
			out.thread = str(lines[picked].substr(1, lines[picked].find('"', 1) - 1));
			for (size_t index = picked + 1; index < lines.size() && !Trimmed(lines[index]).empty(); ++index) {
				const std::string_view line = Trimmed(lines[index]);
				if (const size_t at = line.find("sysTid="); line.starts_with("| ") && at != std::string_view::npos) {
					std::string_view rest = line.substr(at + 7);
					u64 tid = 0;
					if (ReadNumber(rest, tid, 10)) {
						out.tid = static_cast<u32>(tid);
					}
					continue;
				}
				Frame frame;
				if (ParseFrame(line, frame)) {
					out.frames.push_back(std::move(frame));
				}
			}
			return true;
		}

	} // anonymous namespace

	bool ParseFrame(std::string_view text, Frame& out) {
		out = Frame{};
		std::string_view rest = Trimmed(text);
		out.raw = str(rest);
		if (rest.starts_with("native: ")) {
			rest.remove_prefix(8);
		}
		if (!rest.starts_with('#')) {
			return false;
		}
		rest.remove_prefix(1);
		u64 index = 0;
		if (!ReadNumber(rest, index, 10) || !rest.starts_with(" pc ")) {
			return false;
		}
		rest.remove_prefix(4);
		if (!ReadNumber(rest, out.pc, 16)) {
			return false;
		}
		out.index = static_cast<u32>(index);
		rest = Trimmed(rest);
		const size_t groups = rest.find(" (");
		out.path = str(Trimmed(rest.substr(0, groups)));
		rest = groups == std::string_view::npos ? std::string_view{} : rest.substr(groups + 1);
		while (rest.starts_with('(')) {
			int depth = 0;
			size_t end = 0;
			for (; end < rest.size(); ++end) {
				depth += rest[end] == '(' ? 1 : (rest[end] == ')' ? -1 : 0);
				if (depth == 0) {
					break;
				}
			}
			if (end >= rest.size()) {
				break;
			}
			const std::string_view group = rest.substr(1, end - 1);
			if (group.starts_with("BuildId: ")) {
				out.buildId = str(Trimmed(group.substr(9)));
			} else if (!group.starts_with("offset ")) {
				out.symbol = str(group);
			}
			rest = Trimmed(rest.substr(end + 1));
		}
		const size_t inside = out.path.rfind('!');
		const size_t slash = out.path.rfind('/');
		out.library = inside != str::npos ? out.path.substr(inside + 1) : (slash != str::npos ? out.path.substr(slash + 1) : out.path);
		return true;
	}

	void DumpReader::Begin() {
		_dump = Dump{};
		_reading = true;
		_inFrames = false;
	}

	bool DumpReader::End() {
		_reading = false;
		_inFrames = false;
		if (_dump.frames.empty() || (!_package.empty() && _dump.process != _package)) {
			_dump = Dump{};
			return false;
		}
		_ready = std::move(_dump);
		_dump = Dump{};
		return true;
	}

	bool DumpReader::Feed(std::string_view message) {
		const std::string_view line = Trimmed(message);
		if (line.starts_with("*** *** ***")) {
			const bool ended = _reading && End();
			Begin();
			return ended;
		}
		if (!_reading) {
			return false;
		}
		if (line.starts_with("pid: ")) {
			std::string_view rest = line.substr(5);
			u64 pid = 0;
			ReadNumber(rest, pid, 10);
			_dump.pid = static_cast<u32>(pid);
			const str tid = Between(line, "tid: ", ",");
			u64 thread = 0;
			std::string_view tidRest = tid;
			if (ReadNumber(tidRest, thread, 10)) {
				_dump.tid = static_cast<u32>(thread);
			}
			_dump.thread = Between(line, "name: ", ">>>");
			_dump.process = Between(line, ">>> ", " <<<");
			return false;
		}
		if (line.starts_with("signal ")) {
			_dump.signal = str(line);
			return false;
		}
		if (line.starts_with("Abort message: ")) {
			std::string_view text = line.substr(15);
			if (text.size() >= 2 && text.front() == '\'' && text.back() == '\'') {
				text = text.substr(1, text.size() - 2);
			}
			_dump.abortMessage = str(text);
			return false;
		}
		if (line == "backtrace:") {
			_inFrames = true;
			return false;
		}
		if (!_inFrames) {
			return false;
		}
		Frame frame;
		if (ParseFrame(line, frame)) {
			_dump.frames.push_back(std::move(frame));
			return false;
		}
		return !_dump.frames.empty() && End();
	}

	bool DumpReader::Finish() {
		return _reading && End();
	}

	Dump DumpReader::Take() {
		Dump out = std::move(_ready);
		_ready = Dump{};
		return out;
	}

	bool IsNotRespondingLine(std::string_view message, std::string_view package) {
		std::string_view line = Trimmed(message);
		if (package.empty() || !line.starts_with("ANR in ")) {
			return false;
		}
		line.remove_prefix(7);
		return line.starts_with(package) && (line.size() == package.size() || line[package.size()] == ' ');
	}

	bool ReadNotRespondingReport(std::string_view text, std::string_view package, u32 pid, Dump& out) {
		Vector<std::string_view> lines{GetMemoryResource(MemTag::Editor)};
		SplitLines(text, lines);
		bool found = false;
		size_t begin = lines.size();
		auto finish = [&](size_t end) {
			Dump entry;
			if (begin < end && ReadReportEntry(std::span<const std::string_view>(lines).subspan(begin, end - begin), package, pid, entry)) {
				out = std::move(entry);
				found = true;
			}
		};
		for (size_t index = 0; index < lines.size(); ++index) {
			if (lines[index].find(" data_app_anr (") != std::string_view::npos) {
				finish(index);
				begin = index + 1;
			}
		}
		finish(lines.size());
		return found;
	}

	void IndexSymbols(const str& root, Symbols& out) {
		HashMap<str, bool> tables{GetMemoryResource(MemTag::Editor)};
		std::error_code ec;
		for (fs::recursive_directory_iterator it(fs::path{root}, ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code fileEc;
			if (!it->is_regular_file(fileEc) || it->path().extension() != ".so") {
				continue;
			}
			std::ifstream stream(it->path(), std::ios::binary);
			const Vector<u8> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>(), GetMemoryResource(MemTag::Editor));
			AndroidLibraryReader::Library library;
			str error;
			if (AndroidLibraryReader::Read(bytes, library, error) && !library.buildId.empty()) {
				const str path = it->path().generic_string();
				const auto [table, added] = tables.try_emplace(library.buildId, library.hasSymbolTable);
				str& kept = out.libraries[library.buildId];
				if (added || (library.hasSymbolTable && !table->second) || (library.hasSymbolTable == table->second && path < kept)) {
					table->second = library.hasSymbolTable;
					kept = path;
				}
			}
		}
	}

	void ParseSymbolizerOutput(std::string_view output, Vector<Resolved>& out) {
		out.clear();
		Vector<std::string_view> lines{GetMemoryResource(MemTag::Editor)};
		size_t at = 0;
		while (at <= output.size()) {
			const size_t end = std::min(output.find('\n', at), output.size());
			std::string_view line = output.substr(at, end - at);
			if (!line.empty() && line.back() == '\r') {
				line.remove_suffix(1);
			}
			lines.push_back(line);
			at = end + 1;
		}
		size_t index = 0;
		while (index < lines.size()) {
			if (lines[index].empty()) {
				++index;
				continue;
			}
			Resolved resolved;
			resolved.function = lines[index] == "??" ? str() : str(lines[index]);
			const std::string_view where = index + 1 < lines.size() ? lines[index + 1] : std::string_view{};
			const size_t column = where.rfind(':');
			const size_t row = column == std::string_view::npos ? std::string_view::npos : where.rfind(':', column - 1);
			if (row != std::string_view::npos) {
				const std::string_view file = where.substr(0, row);
				std::string_view number = where.substr(row + 1, column - row - 1);
				u64 line = 0;
				if (file != "??" && ReadNumber(number, line, 10)) {
					resolved.file = str(file);
					resolved.line = static_cast<u32>(line);
				}
			}
			out.push_back(std::move(resolved));
			index += 2;
		}
	}

	bool Symbolize(const str& symbolizer, const str& library, std::span<const u64> addresses, Vector<Resolved>& out, str& error) {
		out.clear();
		if (addresses.empty()) {
			return true;
		}
		str command = QuoteCommandArgument(symbolizer) + " --no-inlines --demangle " + QuoteCommandArgument("--obj=" + library);
		for (u64 address : addresses) {
			command += std::format(" 0x{:x}", address);
		}
		ChildProcess child;
		if (!child.Start(command, fs::path{library}.parent_path().generic_string())) {
			error = "llvm-symbolizer couldn't be started";
			return false;
		}
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(SYMBOLIZER_SECONDS);
		while (!child.TryFinish(exitCode)) {
			if (std::chrono::steady_clock::now() > deadline) {
				child.Kill();
				error = "llvm-symbolizer didn't answer";
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		child.DrainLines(lines);
		str output;
		for (const str& line : lines) {
			output += line + "\n";
		}
		if (exitCode != 0) {
			error = std::format("llvm-symbolizer failed (exit code {}): {}", exitCode, output);
			return false;
		}
		ParseSymbolizerOutput(output, out);
		if (out.size() != addresses.size()) {
			error = std::format("llvm-symbolizer answered {} of {} addresses", out.size(), addresses.size());
			return false;
		}
		return true;
	}

	str FindSymbolizer(const str& sdkRoot) {
		const str executable = "llvm-symbolizer" + str(EditorPlatform::GetExecutableSuffix());
		std::error_code ec;
		// macOS Editor uses AppleClang, so probe bundled/checkout ELF LLVM before compiler discovery
		Vector<str> starts{GetMemoryResource(MemTag::Editor)};
		if (!sdkRoot.empty()) {
			starts.push_back(sdkRoot);
		} else {
			if (const str editorSDK = ScriptProjectOps::GetSDKRoot(); !editorSDK.empty()) {
				starts.push_back(editorSDK);
			}
			if (const str editorBin = ScriptProjectOps::GetEditorBinaryDirectory(); !editorBin.empty()) {
				starts.push_back(editorBin);
			}
		}
		for (const str& start : starts) {
			fs::path probe(start);
			for (i32 depth = 0; depth < 6 && !probe.empty(); ++depth) {
				for (const fs::path& candidate : {probe / "Toolchain" / "LLVM" / "bin" / executable,
												  probe / "External" / "Prebuilt" / "llvm-mingw" / "bin" / executable}) {
					if (fs::is_regular_file(candidate, ec)) {
						return candidate.generic_string();
					}
				}
				const fs::path parent = probe.parent_path();
				if (parent == probe) {
					break;
				}
				probe = parent;
			}
		}
		CppToolchain::DiscoveryOptions options;
		options.sdkRoot = sdkRoot;
		options.probeVersions = false;
		const CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(options);
		if (toolchain.compiler.path.empty()) {
			return {};
		}
		const str candidate = fs::path{toolchain.compiler.path}.parent_path().generic_string() + "/" + executable;
		return fs::is_regular_file(fs::path{candidate}, ec) ? candidate : str();
	}

	void Describe(const Dump& dump, const Symbols& symbols, const str& symbolizer, Vector<Row>& out) {
		out.clear();
		HashMap<str, Vector<size_t>> byLibrary{GetMemoryResource(MemTag::Editor)};
		for (size_t index = 0; index < dump.frames.size(); ++index) {
			const auto found = symbols.libraries.find(dump.frames[index].buildId);
			if (!symbolizer.empty() && !dump.frames[index].buildId.empty() && found != symbols.libraries.end()) {
				byLibrary[found->second].push_back(index);
			}
		}
		Vector<Resolved> resolved{GetMemoryResource(MemTag::Editor)};
		resolved.resize(dump.frames.size());
		Vector<bool> matched(dump.frames.size(), false, GetMemoryResource(MemTag::Editor));
		for (const auto& [library, indices] : byLibrary) {
			Vector<u64> addresses{GetMemoryResource(MemTag::Editor)};
			for (size_t index : indices) {
				addresses.push_back(dump.frames[index].pc);
			}
			Vector<Resolved> answers{GetMemoryResource(MemTag::Editor)};
			str error;
			if (!Symbolize(symbolizer, library, addresses, answers, error)) {
				continue;
			}
			for (size_t at = 0; at < indices.size(); ++at) {
				resolved[indices[at]] = std::move(answers[at]);
				matched[indices[at]] = !resolved[indices[at]].function.empty();
			}
		}
		for (size_t index = 0; index < dump.frames.size(); ++index) {
			const Frame& frame = dump.frames[index];
			Row row;
			if (!matched[index]) {
				row.text = frame.raw;
			} else if (resolved[index].file.empty()) {
				row.text = std::format("#{:02} {} ({})", frame.index, resolved[index].function, frame.library);
			} else {
				row.text = std::format("#{:02} {}", frame.index, resolved[index].function);
				row.file = resolved[index].file;
				row.line = resolved[index].line;
			}
			out.push_back(std::move(row));
		}
	}

} // namespace Shalltear::AndroidCrashes
