#include "Web/WebToolchain.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "EditorConfig.h"
#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

namespace Shalltear::WebToolchain {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view EmscriptenUnused[] = {"clang-dxc.exe", "clangd", "clangd.exe",
														 "lld.exe", "wasm32-clang.exe", "wasm32-clang++.exe",
														 "wasm32-wasi-clang.exe", "wasm32-wasi-clang++.exe"};

		std::mutex _checkoutMutex;
		str _checkoutOverride;
		std::atomic<bool> _batch{false};

		str ReadSmallFile(const fs::path& path) {
			std::ifstream stream(path, std::ios::binary);
			return stream ? str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>()) : str();
		}

		str Trimmed(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n\"");
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t end = text.find_last_not_of(" \t\r\n\"");
			return str(text.substr(begin, end - begin + 1));
		}

		JSONValue Child(const JSONValue& value, const char* key) {
			return value.IsObject() ? value[key] : JSONValue{};
		}

		HostArchive ReadArchive(const JSONValue& entry) {
			HostArchive out;
			out.archive.url = str(Child(entry, "url").AsString());
			out.archive.size = static_cast<u64>(Child(entry, "size").AsNumber());
			out.archive.sha256 = str(Child(entry, "sha256").AsString());
			out.kept = static_cast<u64>(Child(entry, "kept").AsNumber());
			return out;
		}

		str FindAboveWith(const str& start, std::string_view relative) {
			if (start.empty()) {
				return {};
			}
			std::error_code ec;
			fs::path probe(start);
			for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
				if (fs::is_regular_file(probe / fs::path(relative), ec)) {
					return probe.generic_string();
				}
				const fs::path parent = probe.parent_path();
				if (parent == probe) {
					break;
				}
				probe = parent;
			}
			return {};
		}

		str FindAbove(std::string_view relative) {
			const str fromSDK = FindAboveWith(ScriptProjectOps::GetSDKRoot(), relative);
			return fromSDK.empty() ? FindAboveWith(ScriptProjectOps::GetEditorBinaryDirectory(), relative) : fromSDK;
		}

		bool IsWindowsHost() {
			return EditorPlatform::GetHostPlatformName() == "Windows";
		}

		bool UsesBundledPython() {
			const std::string_view host = EditorPlatform::GetHostPlatformName();
			return host == "Windows" || host == "MacOS";
		}

		std::string_view HostName() {
			const std::string_view host = EditorPlatform::GetHostPlatformName();
			if (host == "Windows") {
				return "windows";
			}
			if (host == "MacOS") {
				return "macos";
			}
			return "linux";
		}

		std::string_view FolderOf(Tool tool) {
			switch (tool) {
			case Tool::Emscripten:
				return "emscripten";
			case Tool::Node:
				return "node";
			case Tool::Python:
				return "python";
			case Tool::Tint:
				return "tint";
			case Tool::Bindings:
				return "emdawnwebgpu";
			}
			return {};
		}

		str ProgramOn(Tool tool, bool windows) {
			switch (tool) {
			case Tool::Emscripten:
				return "emscripten/.emscripten";
			case Tool::Node:
				return windows ? "node.exe" : "bin/node";
			case Tool::Python:
				return windows ? "python.exe" : "bin/python3";
			case Tool::Tint:
				return windows ? "bin/tint.exe" : "bin/tint";
			case Tool::Bindings:
				return "emdawnwebgpu.port.py";
			}
			return {};
		}

		bool IsFetched(const fs::path& folder, std::string_view version, Tool tool) {
			std::error_code ec;
			return !version.empty() && Trimmed(ReadSmallFile(folder / ".fetched")) == version && fs::is_regular_file(folder / fs::path(GetProgram(tool)), ec);
		}

		Found Look(Tool tool, const str& required, const str& root) {
			Found found;
			found.tool = tool;
			found.required = required;
			const fs::path parent = fs::path(root) / fs::path(FolderOf(tool));
			if (IsFetched(parent / fs::path(required), required, tool)) {
				found.status = Status::Found;
				found.version = required;
				found.folder = (parent / fs::path(required)).generic_string();
				return found;
			}
			Vector<str> others{GetMemoryResource(MemTag::Editor)};
			std::error_code ec;
			for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
				const str name = it->path().filename().generic_string();
				if (name != required && IsFetched(it->path(), name, tool)) {
					others.push_back(name);
				}
			}
			if (!others.empty()) {
				std::sort(others.begin(), others.end());
				found.status = Status::WrongVersion;
				found.version = others.back();
				found.folder = (parent / fs::path(found.version)).generic_string();
			}
			return found;
		}

		str StemOf(const str& url) {
			str name = ToolArchives::FileNameOf(url);
			for (std::string_view suffix : {std::string_view(".tar.gz"), std::string_view(".tar.xz"), std::string_view(".zip")}) {
				if (name.ends_with(suffix)) {
					return name.substr(0, name.size() - suffix.size());
				}
			}
			return name;
		}

		bool IsTar(const str& url) {
			return !url.ends_with(".zip");
		}

		bool EmscriptenKept(std::string_view relative) {
			const size_t slash = relative.find('/');
			const std::string_view top = relative.substr(0, slash);
			if (top == "bin") {
				const std::string_view name = relative.substr(relative.find_last_of('/') + 1);
				return std::find(std::begin(EmscriptenUnused), std::end(EmscriptenUnused), name) == std::end(EmscriptenUnused);
			}
			if (top == "emscripten") {
				return slash == std::string_view::npos || (!relative.substr(slash + 1).starts_with("test/") && relative.substr(slash + 1) != "test");
			}
			return top == "lib";
		}

		void RemoveTree(const fs::path& path) {
			std::error_code ec;
			fs::remove_all(path, ec);
		}

	} // anonymous namespace

	const Found* Discovery::Get(Tool tool) const {
		for (const Found& found : tools) {
			if (found.tool == tool) {
				return &found;
			}
		}
		return nullptr;
	}

	bool Discovery::IsComplete() const {
		if (!error.empty() || tools.empty()) {
			return false;
		}
		for (const Found& found : tools) {
			if (found.status != Status::Found) {
				return false;
			}
		}
		return true;
	}

	bool ParseVersions(std::string_view json, Versions& out, str& error) {
		return ParseVersions(json, HostName(), out, error);
	}

	bool ParseVersions(std::string_view json, std::string_view host, Versions& out, str& error) {
		out = Versions{};
		LinearAllocator arena(json.size() + 64, MemTag::Editor);
		const JSONValue versions = JSONParse(json, arena);
		if (!versions.IsObject()) {
			error = "WebVersions.json isn't a JSON object";
			return false;
		}
		const str hostName(host);
		const JSONValue emscripten = versions["emscripten"];
		const JSONValue node = versions["node"];
		const JSONValue python = versions["python"];
		const JSONValue dawn = versions["dawn"];
		out.emscripten = str(Child(emscripten, "version").AsString());
		out.node = str(Child(node, "version").AsString());
		out.python = str(Child(python, "version").AsString());
		out.dawnTag = str(Child(dawn, "tag").AsString());
		out.chrome = static_cast<i32>(Child(versions["floor"], "chrome").AsInt());
		out.firefox = static_cast<i32>(Child(versions["floor"], "firefox").AsInt());
		out.safari = static_cast<i32>(Child(versions["floor"], "safari").AsInt());
		out.emscriptenArchive = ReadArchive(Child(Child(emscripten, "hosts"), hostName.c_str()));
		out.nodeArchive = ReadArchive(Child(Child(node, "hosts"), hostName.c_str()));
		out.pythonArchive = ReadArchive(Child(Child(python, "hosts"), hostName.c_str()));
		out.tintArchive = ReadArchive(Child(Child(dawn, "hosts"), hostName.c_str()));
		out.bindingsArchive = ReadArchive(Child(dawn, "bindings"));
		out.dawnLicense = ReadArchive(Child(dawn, "license")).archive;
		if (out.emscripten.empty() || out.node.empty() || out.dawnTag.empty()) {
			error = "WebVersions.json is missing a version or Dawn's tag";
			return false;
		}
		return true;
	}

	void SetCheckout(const str& checkout) {
		std::lock_guard lock(_checkoutMutex);
		_checkoutOverride = checkout;
	}

	str FindCheckout() {
		{
			std::lock_guard lock(_checkoutMutex);
			if (!_checkoutOverride.empty()) {
				return _checkoutOverride;
			}
		}
		return FindAbove(VersionsInCheckout);
	}

	bool LoadVersions(Versions& out, str& outCheckout, str& error) {
		outCheckout = FindCheckout();
		if (!outCheckout.empty()) {
			return ParseVersions(ReadSmallFile(fs::path(outCheckout) / fs::path(VersionsInCheckout)), out, error);
		}
		const str sdk = FindAbove(VersionsInSDK);
		if (sdk.empty()) {
			error = str(VersionsInCheckout) + " was not found";
			return false;
		}
		return ParseVersions(ReadSmallFile(fs::path(sdk) / fs::path(VersionsInSDK)), out, error);
	}

	str FloorText(const Versions& versions) {
		if (versions.chrome <= 0 || versions.firefox <= 0 || versions.safari <= 0) {
			return "a browser with WebGPU and WebAssembly stack switching";
		}
		return std::format("Chrome or Edge {}, Firefox {} or Safari {}", versions.chrome, versions.firefox, versions.safari);
	}

	str FloorText() {
		Versions versions;
		str checkout;
		str error;
		return FloorText(LoadVersions(versions, checkout, error) ? versions : Versions{});
	}

	std::string_view GetToolName(Tool tool) {
		switch (tool) {
		case Tool::Emscripten:
			return "Emscripten";
		case Tool::Node:
			return "Node.js";
		case Tool::Python:
			return "Python";
		case Tool::Tint:
			return "Tint";
		case Tool::Bindings:
			return "Dawn's bindings";
		}
		return {};
	}

	str GetRequiredVersion(const Versions& versions, Tool tool) {
		switch (tool) {
		case Tool::Emscripten:
			return versions.emscripten;
		case Tool::Node:
			return versions.node;
		case Tool::Python:
			return versions.python;
		case Tool::Tint:
		case Tool::Bindings:
			return versions.dawnTag;
		}
		return {};
	}

	const HostArchive& GetArchive(const Versions& versions, Tool tool) {
		switch (tool) {
		case Tool::Emscripten:
			return versions.emscriptenArchive;
		case Tool::Node:
			return versions.nodeArchive;
		case Tool::Python:
			return versions.pythonArchive;
		case Tool::Tint:
			return versions.tintArchive;
		case Tool::Bindings:
			return versions.bindingsArchive;
		}
		return versions.emscriptenArchive;
	}

	str GetProgram(Tool tool) {
		return ProgramOn(tool, IsWindowsHost());
	}

	str GetCacheRoot() {
		const Path userData = FileSystem::GetUserDataDirectory();
		return userData.ToString().empty() ? str() : (userData / "Shalltear" / "Web").ToString();
	}

	DiscoveryOptions GetDefaultDiscovery(const str& checkout) {
		DiscoveryOptions options;
		options.folderSetting = EditorConfig::ReadWebPreferences().toolsFolder;
		options.cacheRoot = GetCacheRoot();
		options.checkoutRoot = checkout.empty() ? str() : checkout + "/External/Prebuilt/web";
		const char* emsdk = std::getenv("EMSDK");
		options.emsdk = emsdk ? str(emsdk) : str();
		return options;
	}

	Discovery Discover(const Versions& versions, const str& root) {
		Discovery discovery;
		discovery.root = root;
		discovery.tools.push_back(Look(Tool::Emscripten, versions.emscripten, root));
		discovery.tools.push_back(Look(Tool::Node, versions.node, root));
		if (UsesBundledPython()) {
			discovery.tools.push_back(Look(Tool::Python, versions.python, root));
		}
		discovery.tools.push_back(Look(Tool::Tint, versions.dawnTag, root));
		discovery.tools.push_back(Look(Tool::Bindings, versions.dawnTag, root));
		return discovery;
	}

	Discovery Discover(const Versions& versions, const DiscoveryOptions& options) {
		Discovery chosen;
		Vector<str> notes{GetMemoryResource(MemTag::Editor)};
		for (const auto& [root, source] : {std::pair<const str&, std::string_view>{options.folderSetting, "the Web Tools Folder setting"},
										   std::pair<const str&, std::string_view>{options.cacheRoot, "this computer's download"},
										   std::pair<const str&, std::string_view>{options.checkoutRoot, "the checkout"}}) {
			if (root.empty()) {
				continue;
			}
			Discovery discovery = Discover(versions, root);
			discovery.source = str(source);
			for (const Found& found : discovery.tools) {
				if (found.status == Status::WrongVersion) {
					notes.push_back(std::format("{} {} in {} at {} (required {})", GetToolName(found.tool), found.version, source, found.folder, found.required));
				}
			}
			if (chosen.IsComplete()) {
				continue;
			}
			if (discovery.IsComplete() || chosen.tools.empty() || chosen.root == options.cacheRoot) {
				chosen = std::move(discovery);
			}
		}
		if (!options.emsdk.empty()) {
			const str version = Trimmed(ReadSmallFile(fs::path(options.emsdk) / "upstream" / "emscripten" / "emscripten-version.txt"));
			if (version != versions.emscripten) {
				notes.push_back(std::format("Emscripten {} through EMSDK at {} (required {})", version.empty() ? str("of no known version") : version, options.emsdk,
											versions.emscripten));
			}
		}
		if (chosen.tools.empty() && chosen.error.empty()) {
			chosen.error = "a folder for the Web tools (no user data folder/checkout)";
		}
		for (const str& note : notes) {
			if (!chosen.IsComplete() || note.find(chosen.root) == str::npos) {
				chosen.notes.push_back(note);
			}
		}
		return chosen;
	}

	Discovery DiscoverTools() {
		Versions versions;
		str checkout;
		str error;
		if (!LoadVersions(versions, checkout, error)) {
			Discovery discovery;
			discovery.error = checkout.empty() ? str(VersionsInCheckout) : "a readable WebVersions.json (" + error + ")";
			return discovery;
		}
		return Discover(versions, GetDefaultDiscovery(checkout));
	}

	Discovery DiscoverInCheckout() {
		Versions versions;
		str checkout;
		str error;
		if (!LoadVersions(versions, checkout, error) || checkout.empty()) {
			Discovery discovery;
			discovery.error = checkout.empty() ? str(VersionsInCheckout) : "a readable WebVersions.json (" + error + ")";
			return discovery;
		}
		return Discover(versions, checkout + "/External/Prebuilt/web");
	}

	str FindTint(const Versions& versions, const str& checkout) {
		if (checkout.empty()) {
			return {};
		}
		const Found found = Look(Tool::Tint, versions.dawnTag, checkout + "/External/Prebuilt/web");
		return found.status == Status::Found ? found.folder + "/" + GetProgram(Tool::Tint) : str();
	}

	str FindTint(const Discovery& discovery) {
		const Found* tint = discovery.Get(Tool::Tint);
		return tint && tint->status == Status::Found ? tint->folder + "/" + GetProgram(Tool::Tint) : str();
	}

	str Describe(const Discovery& discovery) {
		if (!discovery.error.empty()) {
			return std::format("  NOT FOUND {}\n", discovery.error);
		}
		str out = discovery.source.empty() ? str() : std::format("  from {} ({})\n", discovery.source, discovery.root);
		for (const Found& found : discovery.tools) {
			const std::string_view name = GetToolName(found.tool);
			switch (found.status) {
			case Status::Found:
				out += std::format("  {:<16} {}  ({})\n", name, found.version, found.folder);
				break;
			case Status::WrongVersion:
				out += std::format("  {:<16} FOUND {} (required {}) at {}\n", name, found.version, found.required, found.folder);
				break;
			default:
				out += std::format("  {:<16} NOT FOUND (required {})\n", name, found.required);
				break;
			}
		}
		for (const str& note : discovery.notes) {
			out += std::format("  not used: {}\n", note);
		}
		return out;
	}

	str DescribeMissing(const Discovery& discovery) {
		if (!discovery.error.empty()) {
			return discovery.error;
		}
		str out;
		for (const Found& found : discovery.tools) {
			if (found.status == Status::Found) {
				continue;
			}
			out += out.empty() ? "" : ", ";
			const std::string_view name = GetToolName(found.tool);
			out += found.status == Status::WrongVersion ? std::format("{} {} (found {})", name, found.required, found.version)
														: std::format("{} {}", name, found.required);
		}
		return out;
	}

	str FindPython(const Discovery& discovery) {
		if (!UsesBundledPython()) {
			return EditorPlatform::FindSystemTool("python3");
		}
		const Found* python = discovery.Get(Tool::Python);
		return python && python->status == Status::Found ? python->folder + "/" + GetProgram(Tool::Python) : str();
	}

	Vector<Tool> GetMissingTools(const Discovery& discovery) {
		Vector<Tool> out{GetMemoryResource(MemTag::Editor)};
		for (const Found& found : discovery.tools) {
			if (found.status != Status::Found) {
				out.push_back(found.tool);
			}
		}
		return out;
	}

	ToolArchives::Item MakeItem(const Versions& versions, Tool tool, const str& root) {
		const bool windows = IsWindowsHost();
		const HostArchive& archive = GetArchive(versions, tool);
		ToolArchives::Item item;
		item.name = str(GetToolName(tool));
		item.version = GetRequiredVersion(versions, tool);
		item.archive = archive.archive;
		item.folder = std::format("{}/{}/{}", root, FolderOf(tool), item.version);
		const str program = ProgramOn(tool, windows);
		item.present = [program](const str& folder) {
			std::error_code ec;
			return fs::is_regular_file(fs::path(folder) / fs::path(program), ec);
		};
		const bool tar = IsTar(archive.archive.url);
		item.unpack = tar ? ToolArchives::Unpack::Tar : ToolArchives::Unpack::Zip;
		const str stem = StemOf(archive.archive.url);
		switch (tool) {
		case Tool::Emscripten:
			item.present = [](const str& folder) {
				std::error_code ec;
				return fs::is_regular_file(fs::path(folder) / "emscripten" / "emcc.py", ec);
			};
			if (tar) {
				item.subfolder = "install";
			} else {
				item.wanted = [](std::string_view name) -> str {
					return name.starts_with("install/") && EmscriptenKept(name.substr(8)) ? str(name.substr(8)) : str();
				};
			}
			item.installed = [versions, root](const str& folder, str& error) {
				RemoveTree(fs::path(folder) / "emscripten" / "test");
				for (std::string_view name : EmscriptenUnused) {
					std::error_code ec;
					fs::remove(fs::path(folder) / "bin" / fs::path(name), ec);
				}
				return WriteEmscriptenConfig(versions, root, error);
			};
			break;
		case Tool::Node:
			if (tar) {
				item.members = {stem + "/" + program, stem + "/LICENSE"};
				item.subfolder = stem;
			} else {
				item.wanted = [stem, program](std::string_view name) -> str {
					const str prefix = stem + "/";
					if (!name.starts_with(prefix)) {
						return {};
					}
					const std::string_view relative = name.substr(prefix.size());
					return relative == program || relative == "LICENSE" ? str(relative) : str();
				};
			}
			break;
		case Tool::Tint:
			item.members = {stem + "/" + program};
			item.subfolder = stem;
			if (!versions.dawnLicense.url.empty()) {
				item.files.push_back(ToolArchives::File{versions.dawnLicense, "LICENSE"});
			}
			break;
		case Tool::Bindings:
			item.wanted = [](std::string_view name) -> str {
				return name.starts_with("emdawnwebgpu_pkg/") ? str(name.substr(17)) : str();
			};
			break;
		case Tool::Python:
			if (tar) {
				item.firstSubfolder = true;
			}
			break;
		}
		return item;
	}

	bool WriteEmscriptenConfig(const Versions& versions, const str& root, str& error) {
		const fs::path folder = fs::path(root) / "emscripten" / versions.emscripten / "emscripten";
		std::error_code ec;
		if (!fs::is_directory(folder, ec)) {
			return true;
		}
		const str config = std::format("import os\nimport sys\nLLVM_ROOT = '$CFGDIR/../bin'\nBINARYEN_ROOT = '$CFGDIR/..'\n"
									   "NODE_JS = '$CFGDIR/../../../node/{}/{}'\nos.environ['EMSDK_PYTHON'] = sys.executable\n",
									   versions.node, GetProgram(Tool::Node));
		std::ofstream stream(folder / ".emscripten", std::ios::binary | std::ios::trunc);
		stream.write(config.data(), static_cast<std::streamsize>(config.size()));
		stream.close();
		if (!stream) {
			error = std::format("couldn't write '{}'", (folder / ".emscripten").generic_string());
			return false;
		}
		// prebuilt cache wiped at 1st compile on stale sanity.txt
		fs::remove(folder / "cache" / "sanity.txt", ec);
		return true;
	}

	void SetBatchMode(bool batch) {
		_batch = batch;
	}

	bool IsBatchMode() {
		return _batch;
	}

} // namespace Shalltear::WebToolchain
