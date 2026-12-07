#include "Web/WebToolchain.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

namespace Shalltear::WebToolchain {

	namespace {

		namespace fs = std::filesystem;

		std::mutex _checkoutMutex;
		str _checkoutOverride;

		str ReadSmallFile(const fs::path& path) {
			std::ifstream stream(path, std::ios::binary);
			return stream ? str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>()) : str();
		}

		str Trimmed(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t end = text.find_last_not_of(" \t\r\n");
			return str(text.substr(begin, end - begin + 1));
		}

		JSONValue Child(const JSONValue& value, const char* key) {
			return value.IsObject() ? value[key] : JSONValue{};
		}

		str FindAbove(const str& start) {
			if (start.empty()) {
				return {};
			}
			std::error_code ec;
			fs::path probe(start);
			for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
				if (fs::is_regular_file(probe / fs::path(VersionsInCheckout), ec)) {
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

		bool IsWindowsHost() {
			return EditorPlatform::GetHostPlatformName() == "Windows";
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

		str ProgramOf(Tool tool) {
			const str exe(EditorPlatform::GetExecutableSuffix());
			switch (tool) {
			case Tool::Emscripten:
				return "emscripten/.emscripten";
			case Tool::Node:
				return IsWindowsHost() ? "node.exe" : "bin/node";
			case Tool::Python:
				return "python.exe";
			case Tool::Tint:
				return "bin/tint" + exe;
			case Tool::Bindings:
				return "emdawnwebgpu.port.py";
			}
			return {};
		}

		bool IsFetched(const fs::path& folder, std::string_view version, Tool tool) {
			std::error_code ec;
			return !version.empty() && Trimmed(ReadSmallFile(folder / ".fetched")) == version &&
				   fs::is_regular_file(folder / fs::path(ProgramOf(tool)), ec);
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
		out = Versions{};
		LinearAllocator arena(json.size() + 64, MemTag::Editor);
		const JSONValue versions = JSONParse(json, arena);
		if (!versions.IsObject()) {
			error = "WebVersions.json isn't a JSON object";
			return false;
		}
		out.emscripten = str(Child(versions["emscripten"], "version").AsString());
		out.node = str(Child(versions["node"], "version").AsString());
		out.python = str(Child(versions["python"], "version").AsString());
		out.dawnTag = str(Child(versions["dawn"], "tag").AsString());
		out.chrome = static_cast<i32>(Child(versions["floor"], "chrome").AsInt());
		out.firefox = static_cast<i32>(Child(versions["floor"], "firefox").AsInt());
		out.safari = static_cast<i32>(Child(versions["floor"], "safari").AsInt());
		if (out.emscripten.empty() || out.node.empty() || out.dawnTag.empty()) {
			error = "WebVersions.json is missing a version or Dawn's tag";
			return false;
		}
		return true;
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
		const str fromSDK = FindAbove(ScriptProjectOps::GetSDKRoot());
		return fromSDK.empty() ? FindAbove(FileSystem::GetExecutablePath().ToString()) : fromSDK;
	}

	bool LoadVersions(Versions& out, str& outCheckout, str& error) {
		outCheckout = FindCheckout();
		if (outCheckout.empty()) {
			error = str(VersionsInCheckout) + " was not found";
			return false;
		}
		return ParseVersions(ReadSmallFile(fs::path(outCheckout) / fs::path(VersionsInCheckout)), out, error);
	}

	str FindTint(const Versions& versions, const str& checkout) {
		if (checkout.empty()) {
			return {};
		}
		const Found found = Look(Tool::Tint, versions.dawnTag, checkout + "/External/Prebuilt/web");
		return found.status == Status::Found ? found.folder + "/" + ProgramOf(Tool::Tint) : str();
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

	Discovery Discover(const Versions& versions, const str& root) {
		Discovery discovery;
		discovery.root = root;
		discovery.tools.push_back(Look(Tool::Emscripten, versions.emscripten, root));
		discovery.tools.push_back(Look(Tool::Node, versions.node, root));
		if (IsWindowsHost()) {
			discovery.tools.push_back(Look(Tool::Python, versions.python, root));
		}
		discovery.tools.push_back(Look(Tool::Tint, versions.dawnTag, root));
		discovery.tools.push_back(Look(Tool::Bindings, versions.dawnTag, root));
		return discovery;
	}

	Discovery DiscoverInCheckout() {
		Versions versions;
		str checkout;
		str error;
		if (!LoadVersions(versions, checkout, error)) {
			Discovery discovery;
			discovery.error = checkout.empty() ? str(VersionsInCheckout) : "a readable WebVersions.json (" + error + ")";
			return discovery;
		}
		return Discover(versions, checkout + "/External/Prebuilt/web");
	}

	str Describe(const Discovery& discovery) {
		if (!discovery.error.empty()) {
			return std::format("  NOT FOUND {}\n", discovery.error);
		}
		str out;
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
		if (!IsWindowsHost()) {
			return "python3";
		}
		const Found* python = discovery.Get(Tool::Python);
		return python && python->status == Status::Found ? python->folder + "/" + ProgramOf(Tool::Python) : str();
	}

} // namespace Shalltear::WebToolchain
