#include "Android/AndroidBundle.h"

#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/ChildProcess.h"

#include "ZipWriter.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

namespace Shalltear::AndroidBundle {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 SYMBOL_ALIGNMENT = 4;

		str Quote(const str& value) {
			return QuoteCommandArgument(value);
		}

		str Bundletool(const AndroidTools& tools) {
			return std::format("{} -jar {}", Quote(tools.java), Quote(tools.bundletool));
		}

	} // anonymous namespace

	str RenderConfig() {
		return "{\n\t\"compression\": {\"uncompressedGlob\": [\"assets/**\"]},\n"
			   "\t\"optimizations\": {\"uncompressNativeLibraries\": {\"enabled\": true, \"alignment\": \"PAGE_ALIGNMENT_16K\"}}\n}\n";
	}

	void CollectSymbols(const str& symbolsFolder, std::string_view abi, Vector<SymbolFile>& out) {
		out.clear();
		std::error_code ec;
		const fs::path folder = fs::path{symbolsFolder} / fs::path(abi);
		for (fs::directory_iterator file(folder, ec), end; !ec && file != end; file.increment(ec)) {
			std::error_code fileEc;
			if (file->is_regular_file(fileEc) && file->path().extension() == ".so") {
				out.push_back(SymbolFile{str(abi), file->path().filename().generic_string(), file->path().generic_string()});
			}
		}
		std::sort(out.begin(), out.end(), [](const SymbolFile& a, const SymbolFile& b) { return a.library < b.library; });
	}

	bool WriteSymbolsZip(std::span<const SymbolFile> symbols, const str& output, str& error) {
		if (symbols.empty()) {
			error = "no unstripped library to write symbols from";
			return false;
		}
		ZipWriter writer;
		for (const SymbolFile& symbol : symbols) {
			writer.AddFile(std::format("{}/{}.dbg", symbol.abi, symbol.library), symbol.source, SYMBOL_ALIGNMENT);
		}
		std::error_code ec;
		fs::create_directories(fs::path{output}.parent_path(), ec);
		return writer.Finish(output, error);
	}

	str MakeBuildBundleCommand(const AndroidTools& tools, std::span<const str> modules, const str& config, std::span<const SymbolFile> symbols,
							   const str& output) {
		str list;
		for (const str& module : modules) {
			list += (list.empty() ? "" : ",") + module;
		}
		str command = std::format("{} build-bundle {} {} {} --overwrite", Bundletool(tools), Quote("--modules=" + list), Quote("--output=" + output),
								  Quote("--config=" + config));
		for (const SymbolFile& symbol : symbols) {
			command += " " + Quote(std::format("--metadata-file={}/{}/{}.dbg:{}", SymbolsNamespace, symbol.abi, symbol.library, symbol.source));
		}
		return command;
	}

	str MakeValidateCommand(const AndroidTools& tools, const str& bundle) {
		return std::format("{} validate {}", Bundletool(tools), Quote("--bundle=" + bundle));
	}

	str MakeDumpConfigCommand(const AndroidTools& tools, const str& bundle) {
		return std::format("{} dump config {}", Bundletool(tools), Quote("--bundle=" + bundle));
	}

	str MakeBuildApksCommand(const AndroidTools& tools, const ApkSetDesc& desc, const AndroidSigning::Key& debugKey) {
		str command = std::format("{} build-apks {} {} {} --overwrite", Bundletool(tools), Quote("--bundle=" + desc.bundle), Quote("--output=" + desc.output),
								  Quote("--aapt2=" + tools.aapt2));
		if (desc.localTesting) {
			command += " --local-testing";
		}
		if (desc.mode.empty()) {
			command += " --connected-device " + Quote("--adb=" + tools.adb);
			if (!desc.serial.empty()) {
				command += " " + Quote("--device-id=" + desc.serial);
			}
		} else {
			command += " " + Quote("--mode=" + desc.mode);
		}
		command += std::format(" {} {} {} {}", Quote("--ks=" + debugKey.keystore), Quote("--ks-key-alias=" + debugKey.alias),
							   Quote("--ks-pass=pass:" + debugKey.storePassword), Quote("--key-pass=pass:" + debugKey.keyPassword));
		return command;
	}

	str MakeInstallApksCommand(const AndroidTools& tools, const str& apkSet, std::string_view serial) {
		str command = std::format("{} install-apks {} {}", Bundletool(tools), Quote("--apks=" + apkSet), Quote("--adb=" + tools.adb));
		if (!serial.empty()) {
			command += " " + Quote("--device-id=" + str(serial));
		}
		return command;
	}

	bool MeasureModule(const str& bundle, std::string_view module, u64& outBytes, str& error) {
		outBytes = 0;
		Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Editor)};
		if (!ReadZipDirectory(bundle, entries, error)) {
			return false;
		}
		const str prefix = str(module) + "/";
		for (const ZipEntryInfo& entry : entries) {
			if (entry.name.starts_with(prefix)) {
				outBytes += entry.compressedSize;
			}
		}
		return true;
	}

	bool ReadEntry(const str& archive, std::string_view entry, Vector<u8>& out, str& error) {
		ZipReader reader;
		if (!reader.Open(archive, error)) {
			return false;
		}
		for (const ZipEntryInfo& info : reader.GetEntries()) {
			if (info.name == entry) {
				return reader.Read(info, out, error);
			}
		}
		error = std::format("'{}' has no '{}'", archive, entry);
		return false;
	}

	bool ExtractEntry(const str& archive, std::string_view entry, const str& output, str& error) {
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		if (!ReadEntry(archive, entry, bytes, error)) {
			return false;
		}
		std::error_code ec;
		fs::create_directories(fs::path{output}.parent_path(), ec);
		std::ofstream stream(fs::path{output}, std::ios::binary | std::ios::trunc);
		stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!stream) {
			error = std::format("couldn't write '{}'", output);
			return false;
		}
		return true;
	}

} // namespace Shalltear::AndroidBundle
