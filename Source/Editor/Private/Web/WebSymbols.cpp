#include "Web/WebSymbols.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Platform/EditorPlatform.h"
#include "Web/WebToolchain.h"

#include <cctype>
#include <charconv>
#include <chrono>
#include <climits>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <thread>

namespace Shalltear::WebSymbols {

	namespace {

		constexpr std::string_view Marker = "wasm-function[";
		constexpr std::chrono::seconds SymbolizerDeadline{10};

		bool ParseUnsigned(std::string_view text, u64& out, int base) {
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out, base);
			return !text.empty() && error == std::errc() && end == text.data() + text.size();
		}

		std::string_view Trim(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			if (begin == std::string_view::npos) {
				return {};
			}
			return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
		}

		str ReadAll(const std::filesystem::path& path) {
			std::ifstream file(path, std::ios::binary);
			return file ? str((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()) : str();
		}

	} // anonymous namespace

	bool ParseLine(std::string_view line, Frame& out) {
		const size_t at = line.find(Marker);
		if (at == std::string_view::npos) {
			return false;
		}
		const size_t start = at + Marker.size();
		const size_t close = line.find(']', start);
		u64 index = 0;
		if (close == std::string_view::npos || !ParseUnsigned(line.substr(start, close - start), index, 10) || index > UINT32_MAX) {
			return false;
		}
		out = Frame{};
		out.function = static_cast<u32>(index);
		if (line.substr(close + 1).starts_with(":0x")) {
			const size_t from = close + 4;
			size_t to = from;
			while (to < line.size() && std::isxdigit(static_cast<unsigned char>(line[to]))) {
				++to;
			}
			out.hasOffset = ParseUnsigned(line.substr(from, to - from), out.offset, 16);
		}
		return true;
	}

	void ReadSymbolMap(std::string_view text, SymbolMap& out) {
		for (size_t at = 0; at < text.size();) {
			const size_t end = std::min(text.find('\n', at), text.size());
			const std::string_view line = Trim(text.substr(at, end - at));
			const size_t colon = line.find(':');
			u64 index = 0;
			if (colon != std::string_view::npos && ParseUnsigned(line.substr(0, colon), index, 10) && index <= UINT32_MAX) {
				out[static_cast<u32>(index)] = str(line.substr(colon + 1));
			}
			at = end + 1;
		}
	}

	bool Symbolize(const str& symbolizer, const str& debugFile, u64 offset, Location& out, str& outError) {
		const str command = std::format("{} -e {} 0x{:x}", QuoteCommandArgument(symbolizer), QuoteCommandArgument(debugFile), offset);
		ChildProcess child;
		if (!child.Start(command, {})) {
			outError = std::format("couldn't start {}", command);
			return false;
		}
		const auto deadline = std::chrono::steady_clock::now() + SymbolizerDeadline;
		i32 exitCode = 0;
		while (!child.TryFinish(exitCode)) {
			if (std::chrono::steady_clock::now() > deadline) {
				child.Kill();
				outError = std::format("{} didn't finish in {} s", command, SymbolizerDeadline.count());
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		child.DrainLines(lines);
		if (exitCode != 0 || lines.size() < 2) {
			outError = std::format("{} answered nothing (exit {})", command, exitCode);
			return false;
		}
		out = Location{};
		out.function = Trim(lines[0]) == "??" ? str() : str(Trim(lines[0]));
		std::string_view place = Trim(lines[1]);
		const size_t column = place.rfind(':');
		const size_t row = column == std::string_view::npos ? std::string_view::npos : place.rfind(':', column - 1);
		u64 number = 0;
		if (row != std::string_view::npos && ParseUnsigned(place.substr(row + 1, column - row - 1), number, 10) && place.substr(0, row) != "??") {
			out.file = str(place.substr(0, row));
			out.line = static_cast<u32>(number);
		}
		return !out.function.empty() || !out.file.empty();
	}

	bool Resolve(std::string_view line, const SymbolMap& names, const str& symbolizer, const str& debugFile, Location& out) {
		Frame frame;
		if (!ParseLine(line, frame)) {
			return false;
		}
		out = Location{};
		if (const auto found = names.find(frame.function); found != names.end()) {
			out.function = found->second;
		}
		if (frame.hasOffset && !symbolizer.empty() && !debugFile.empty()) {
			Location symbolized;
			str error;
			if (Symbolize(symbolizer, debugFile, frame.offset, symbolized, error)) {
				out.function = out.function.empty() ? symbolized.function : out.function;
				out.file = symbolized.file;
				out.line = symbolized.line;
			}
		}
		return !out.function.empty() || !out.file.empty();
	}

	str Describe(std::string_view line, const Location& location) {
		str text = str(Trim(line)) + " -> " + (location.function.empty() ? str("(no name)") : location.function);
		if (!location.file.empty()) {
			text += std::format(" ({}:{})", location.file, location.line);
		}
		return text;
	}

	str FindSymbolizer() {
		const WebToolchain::Discovery tools = WebToolchain::DiscoverTools();
		const WebToolchain::Found* emscripten = tools.Get(WebToolchain::Tool::Emscripten);
		if (!emscripten || emscripten->status != WebToolchain::Status::Found) {
			return {};
		}
		const str path = emscripten->folder + "/bin/llvm-symbolizer" + str(EditorPlatform::GetExecutableSuffix());
		std::error_code ec;
		return std::filesystem::is_regular_file(std::filesystem::path(path), ec) ? path : str();
	}

	bool ReadBuildSymbols(const str& buildTree, const str& output, BuildSymbols& out) {
		out = BuildSymbols{};
		const str page = ReadAll(std::filesystem::path(output) / "index.html");
		constexpr std::string_view Script = "<script src=\"Build/";
		constexpr std::string_view Module = "data-module=\"";
		constexpr size_t IdLength = 16;
		const size_t script = page.find(Script);
		const size_t module = script == str::npos ? str::npos : page.find(Module, script);
		const size_t moduleEnd = module == str::npos ? str::npos : page.find('"', module + Module.size());
		if (moduleEnd == str::npos || script + Script.size() + IdLength > page.size()) {
			return false;
		}
		const str id = page.substr(script + Script.size(), IdLength);
		const str name = page.substr(module + Module.size(), moduleEnd - module - Module.size());
		ReadSymbolMap(ReadAll(std::filesystem::path(buildTree) / "symbols" / id / (name + ".symbols")), out.names);
		const std::filesystem::path debug = std::filesystem::path(buildTree) / (name + ".wasm.debug.wasm");
		std::error_code ec;
		if (std::filesystem::is_regular_file(debug, ec)) {
			out.debugFile = debug.generic_string();
			out.symbolizer = FindSymbolizer();
		}
		return !out.names.empty() || !out.debugFile.empty();
	}

} // namespace Shalltear::WebSymbols
