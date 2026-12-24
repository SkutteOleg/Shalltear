#include "Web/WebPage.h"

#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Editor/ChildProcess.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

namespace Shalltear::WebPage {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view TitleMark = "{{SHALLTEAR_TITLE}}";
		constexpr std::string_view HeadMark = "{{SHALLTEAR_HEAD}}";
		constexpr std::string_view BootMark = "{{SHALLTEAR_BOOT}}";
		constexpr std::string_view RequiredIds[] = {"canvas", "shalltear-progress", "shalltear-error", "shalltear-not-supported", "shalltear-ended"};
		constexpr u64 FNV_OFFSET = 14695981039346656037ull;
		constexpr u64 FNV_PRIME = 1099511628211ull;
		constexpr std::chrono::seconds CompressDeadline{300};
		constexpr std::string_view CompressScript = R"(const zlib = require("zlib");
const fs = require("fs");
for (const file of process.argv.slice(2)) {
	const data = fs.readFileSync(file);
	fs.writeFileSync(`${file}.br`, zlib.brotliCompressSync(data, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11, [zlib.constants.BROTLI_PARAM_SIZE_HINT]: data.length } }));
	fs.writeFileSync(`${file}.gz`, zlib.gzipSync(data, { level: 9 }));
}
)";

		str EscapeText(std::string_view text) {
			str out;
			for (char c : text) {
				switch (c) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				default:
					out += c;
					break;
				}
			}
			return out;
		}

		str EncodePath(std::string_view text) {
			str out;
			for (char c : text) {
				const unsigned char byte = static_cast<unsigned char>(c);
				const bool plain = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == '-' ||
								   byte == '.' || byte == '_' || byte == '~';
				out += plain ? str(1, c) : std::format("%{:02X}", byte);
			}
			return out;
		}

		bool Replace(str& page, std::string_view mark, std::string_view value) {
			bool found = false;
			for (size_t at = page.find(mark); at != str::npos; at = page.find(mark, at + value.size())) {
				page.replace(at, mark.size(), value);
				found = true;
			}
			return found;
		}

		bool HasId(std::string_view page, std::string_view id) {
			return page.find(std::format("id=\"{}\"", id)) != std::string_view::npos || page.find(std::format("id='{}'", id)) != std::string_view::npos;
		}

		u64 Fnv(std::string_view bytes, u64 hash = FNV_OFFSET) {
			for (char c : bytes) {
				hash = (hash ^ static_cast<unsigned char>(c)) * FNV_PRIME;
			}
			return hash;
		}

		bool ReadVarUint(std::string_view bytes, size_t& at, u64& out) {
			out = 0;
			for (u32 shift = 0; at < bytes.size() && shift < 64; shift += 7) {
				const u8 byte = static_cast<u8>(bytes[at++]);
				out |= static_cast<u64>(byte & 0x7F) << shift;
				if ((byte & 0x80) == 0) {
					return true;
				}
			}
			return false;
		}

		// compile folders in a Debug module's DWARF (never loaded)
		str WithoutDebugSections(std::string_view module) {
			if (module.size() < 8 || module.substr(0, 4) != std::string_view("\0asm", 4)) {
				return str(module);
			}
			str kept(module.substr(0, 8));
			for (size_t at = 8; at < module.size();) {
				const size_t start = at;
				const u8 id = static_cast<u8>(module[at++]);
				u64 size = 0;
				if (!ReadVarUint(module, at, size) || size > module.size() - at) {
					return str(module);
				}
				bool debug = false;
				if (id == 0) {
					size_t name = at;
					u64 length = 0;
					debug = ReadVarUint(module, name, length) && length <= module.size() - name && module.substr(name, length).starts_with(".debug");
				}
				at += size;
				if (!debug) {
					kept += module.substr(start, at - start);
				}
			}
			return kept;
		}

	} // anonymous namespace

	bool CheckTemplate(std::string_view page, std::string_view name, str& outError) {
		for (std::string_view mark : {TitleMark, HeadMark, BootMark}) {
			if (page.find(mark) == std::string_view::npos) {
				outError = std::format("page template '{}' has no {}.", name, mark);
				return false;
			}
		}
		for (std::string_view id : RequiredIds) {
			if (!HasId(page, id)) {
				outError = std::format("page template '{}' has no element with id '{}'.", name, id);
				return false;
			}
		}
		return true;
	}

	bool Fill(std::string_view page, const PageValues& values, str& out, str& outError) {
		out = str(page);
		str head;
		if (values.icons) {
			head += "<link rel=\"icon\" href=\"favicon.png\">\n<link rel=\"manifest\" href=\"manifest.webmanifest\">\n";
		}
		if (values.fixedAspect.x > 0 && values.fixedAspect.y > 0) {
			head += std::format("<style>.shalltear-container {{ inset: 0; margin: auto; aspect-ratio: {0} / {1}; width: min(100vw, calc(100vh * {0} / {1})); "
								"height: min(100vh, calc(100vw * {1} / {0})); }}</style>\n",
								values.fixedAspect.x, values.fixedAspect.y);
		}
		str downloads;
		for (const BuildFile& file : values.downloads) {
			downloads += std::format("{}{}:{}:{:016x}", downloads.empty() ? "" : " ", EncodePath(file.name), file.size, file.hash);
		}
		const str boot = std::format("<script src=\"{}/{}\" data-module=\"{}\" data-families=\"{}\" data-isolation=\"{}\" data-floor=\"{}\" "
									 "data-caching=\"{}\" data-files=\"{}\"></script>",
									 values.buildFolder, LoaderScript, EncodePath(values.moduleName), EscapeText(values.families),
									 values.isolationWorker ? "1" : "0", EscapeText(values.floor), values.dataCaching ? "1" : "0", downloads);
		for (const auto& [mark, value] : {std::pair{TitleMark, EscapeText(values.title)}, std::pair{HeadMark, head}, std::pair{BootMark, boot}}) {
			if (!Replace(out, mark, value)) {
				outError = std::format("the page template has no {} mark", mark);
				out.clear();
				return false;
			}
		}
		return true;
	}

	str HeadersFile() {
		return "/*\n  Cross-Origin-Opener-Policy: same-origin\n  Cross-Origin-Embedder-Policy: require-corp\n"
			   "/Build/*\n  Cache-Control: public, max-age=31536000, immutable\n";
	}

	str Manifest(std::string_view title, bool icons) {
		JSONValue manifest = JSONValue::MakeObject();
		manifest.AddMember("name", JSONValue::MakeString(title));
		manifest.AddMember("short_name", JSONValue::MakeString(title));
		manifest.AddMember("start_url", JSONValue::MakeString("./index.html"));
		manifest.AddMember("display", JSONValue::MakeString("fullscreen"));
		manifest.AddMember("background_color", JSONValue::MakeString("black"));
		if (icons) {
			JSONValue list = JSONValue::MakeArray();
			for (const auto& [source, size] : {std::pair{"icon-192.png", "192x192"}, std::pair{"icon-512.png", "512x512"}}) {
				JSONValue icon = JSONValue::MakeObject();
				icon.AddMember("src", JSONValue::MakeString(source));
				icon.AddMember("sizes", JSONValue::MakeString(size));
				icon.AddMember("type", JSONValue::MakeString("image/png"));
				list.Push(std::move(icon));
			}
			manifest.AddMember("icons", std::move(list));
		}
		return JSONSerialize(manifest, true) + "\n";
	}

	bool HashFolder(const str& folder, str& outId, Vector<BuildFile>& outFiles, str& outError) {
		std::error_code ec;
		outFiles.clear();
		for (fs::recursive_directory_iterator it(fs::path(folder), ec), end; !ec && it != end; it.increment(ec)) {
			if (!it->is_regular_file(ec)) {
				continue;
			}
			std::ifstream file(it->path(), std::ios::binary);
			const str bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			if (!file.good() && !file.eof()) {
				outError = "couldn't read '" + it->path().generic_string() + "'";
				return false;
			}
			outFiles.push_back({fs::relative(it->path(), fs::path(folder), ec).generic_string(), bytes.size(), Fnv(bytes)});
		}
		if (ec) {
			outError = "couldn't list '" + folder + "': " + ec.message();
			return false;
		}
		std::sort(outFiles.begin(), outFiles.end(), [](const BuildFile& a, const BuildFile& b) { return a.name < b.name; });
		u64 hash = FNV_OFFSET;
		for (const BuildFile& file : outFiles) {
			hash = Fnv(std::format("{}\n{:016x}\n", file.name, file.hash), hash);
		}
		outId = std::format("{:016x}", hash);
		return true;
	}

	bool PlaceBuild(const str& builds, const str& staging, str& outId, Vector<BuildFile>& outFiles, u32& outOlder, str& outError,
					bool keepPreviousBuilds) {
		if (!HashFolder(staging, outId, outFiles, outError)) {
			return false;
		}
		std::error_code ec;
		const fs::path target = fs::path(builds) / outId;
		if (fs::is_directory(target, ec)) {
			fs::remove_all(fs::path(staging), ec);
		} else {
			fs::rename(fs::path(staging), target, ec);
			if (ec) {
				outError = std::format("couldn't move '{}' to '{}': {}", staging, target.generic_string(), ec.message());
				return false;
			}
		}
		outOlder = 0;
		for (fs::directory_iterator it(fs::path(builds), ec), end; !ec && it != end; it.increment(ec)) {
			const str name = it->path().filename().generic_string();
			if (!it->is_directory() || name == outId || name.starts_with(".")) {
				continue;
			}
			if (keepPreviousBuilds) {
				++outOlder;
			} else {
				std::error_code removeEc;
				fs::remove_all(it->path(), removeEc);
			}
		}
		return true;
	}

	bool StageTemplateAssets(const str& templateDir, const str& outputDir, str& outError) {
		if (templateDir.empty()) {
			return true;
		}
		std::error_code ec;
		const fs::path src = fs::weakly_canonical(fs::path(templateDir), ec);
		if (ec || !fs::is_directory(src, ec)) {
			outError = std::format("page template folder '{}' couldn't be opened", templateDir);
			return false;
		}
		const fs::path dst = fs::weakly_canonical(fs::path(outputDir), ec);
		if (ec) {
			outError = std::format("output folder '{}' couldn't be resolved", outputDir);
			return false;
		}
		const fs::path relOut = dst.lexically_relative(src);
		if (dst == src || (!relOut.empty() && relOut.native()[0] != '.')) {
			outError = std::format("output folder '{}' cannot be inside page template folder '{}'", outputDir, templateDir);
			return false;
		}
		for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code fileEc;
			if (!it->is_regular_file(fileEc)) {
				continue;
			}
			const fs::path rel = fs::relative(it->path(), src, fileEc);
			if (fileEc || rel.empty()) {
				continue;
			}
			const str ext = StringUtil::ToLower(rel.extension().generic_string());
			if (ext == ".meta") {
				continue;
			}
			const str firstSeg = StringUtil::ToLower(rel.begin()->generic_string());
			if (firstSeg == "build") {
				continue;
			}
			if (rel.parent_path().empty()) {
				if (firstSeg == "index.html" || firstSeg == "_headers" || firstSeg == "manifest.webmanifest" ||
					firstSeg == "isolation.js" || firstSeg == "favicon.png" || firstSeg == "icon-192.png" || firstSeg == "icon-512.png") {
					continue;
				}
			}
			const fs::path target = dst / rel;
			fs::create_directories(target.parent_path(), fileEc);
			fileEc.clear();
			fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, fileEc);
			if (fileEc) {
				outError = std::format("couldn't copy template asset '{}' ({})", rel.generic_string(), fileEc.message());
				return false;
			}
		}
		if (ec) {
			outError = std::format("couldn't enumerate page template folder '{}': {}", templateDir, ec.message());
			return false;
		}
		return true;
	}

	str WithoutIncludeComments(std::string_view script) {
		str out;
		out.reserve(script.size());
		for (size_t at = 0; at < script.size();) {
			const size_t newline = script.find('\n', at);
			const size_t next = newline == std::string_view::npos ? script.size() : newline + 1;
			const std::string_view line = script.substr(at, next - at);
			if (!line.starts_with("// include: ") && !line.starts_with("// end include: ")) {
				out += line;
			}
			at = next;
		}
		return out;
	}

	void CheckArtifact(const str& output, const PageValues& values, std::span<const str> machinePaths, Vector<str>& outProblems) {
		const fs::path root(output);
		const fs::path build = root / fs::path(values.buildFolder);
		std::error_code ec;
		for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
			if (!it->is_regular_file(ec)) {
				continue;
			}
			const str name = it->path().filename().generic_string();
			const str extension = it->path().extension().generic_string();
			const str relative = fs::relative(it->path(), root, ec).generic_string();
			if (name.ends_with(".debug.wasm") || extension == ".symbols") {
				outProblems.push_back(std::format("'{}' is a debug file (belongs in the build tree, never next to the page)", relative));
			} else if (name == ".emscripten" || extension == ".py" || extension == ".exe" || extension == ".bat" || extension == ".cmd" || extension == ".sh") {
				outProblems.push_back(std::format("'{}' is a tool's file (output should have only the page/build folder/icons)", relative));
			}
		}
		Vector<str> named{GetMemoryResource(MemTag::Editor)};
		named.push_back(str(LoaderScript));
		named.push_back(values.moduleName + ".js");
		named.push_back(values.moduleName + ".wasm");
		if (values.families.empty()) {
			named.push_back("Content.slpak");
		}
		for (size_t at = 0; at < values.families.size();) {
			const size_t space = values.families.find(' ', at);
			const size_t stop = space == str::npos ? values.families.size() : space;
			named.push_back(std::format("Content.{}.slpak", std::string_view(values.families).substr(at, stop - at)));
			at = stop + 1;
		}
		for (const str& name : named) {
			if (!fs::is_regular_file(build / name, ec)) {
				outProblems.push_back(std::format("'{}/{}' is missing (loaded by the page)", values.buildFolder, name));
			}
		}
		for (const str& name : {values.moduleName + ".wasm", values.moduleName + ".js", str(LoaderScript)}) {
			std::ifstream file(build / name, std::ios::binary);
			str bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			if (name.ends_with(".wasm")) {
				bytes = WithoutDebugSections(bytes);
			}
			for (const str& path : machinePaths) {
				str backslashed = path;
				std::replace(backslashed.begin(), backslashed.end(), '/', '\\');
				if (bytes.find(path) != str::npos || bytes.find(backslashed) != str::npos) {
					outProblems.push_back(std::format("'{}/{}' has a path of the build machine ({})", values.buildFolder, name, path));
				}
			}
		}
	}

	Vector<str> CustomSectionNames(std::string_view module) {
		Vector<str> names{GetMemoryResource(MemTag::Editor)};
		if (module.size() < 8 || module.substr(0, 4) != std::string_view("\0asm", 4)) {
			return names;
		}
		for (size_t at = 8; at < module.size();) {
			const u8 id = static_cast<u8>(module[at++]);
			u64 size = 0;
			if (!ReadVarUint(module, at, size) || size > module.size() - at) {
				break;
			}
			size_t name = at;
			u64 length = 0;
			if (id == 0 && ReadVarUint(module, name, length) && length <= module.size() - name) {
				names.push_back(str(module.substr(name, length)));
			}
			at += size;
		}
		return names;
	}

	bool WriteCompressedCopies(const str& node, const str& scratch, std::span<const str> files, str& outError) {
		if (files.empty()) {
			return true;
		}
		std::error_code ec;
		fs::create_directories(fs::path(scratch), ec);
		const fs::path script = fs::path(scratch) / "compress.js";
		std::ofstream(script, std::ios::binary) << CompressScript;
		str command = QuoteCommandArgument(node) + " " + QuoteCommandArgument(script.generic_string());
		for (const str& file : files) {
			command += " " + QuoteCommandArgument(file);
		}
		ChildProcess child;
		if (!child.Start(command, scratch)) {
			outError = std::format("couldn't start Node ({})", node);
			return false;
		}
		const auto deadline = std::chrono::steady_clock::now() + CompressDeadline;
		i32 exitCode = 0;
		while (!child.TryFinish(exitCode)) {
			if (std::chrono::steady_clock::now() > deadline) {
				child.Kill();
				outError = std::format("Node didn't compress the copies in {} s", CompressDeadline.count());
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		child.DrainLines(lines);
		if (exitCode != 0) {
			outError = std::format("Node failed to compress the copies (exit {}){}", exitCode, lines.empty() ? str() : ": " + lines.back());
			return false;
		}
		return true;
	}

} // namespace Shalltear::WebPage
