#include "Web/WebToolchain.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "Platform/EditorPlatform.h"

#include <filesystem>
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

	} // anonymous namespace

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
		if (versions.dawnTag.empty() || checkout.empty()) {
			return {};
		}
		const fs::path folder = fs::path(checkout) / "External" / "Prebuilt" / "web" / "tint" / fs::path(versions.dawnTag);
		if (Trimmed(ReadSmallFile(folder / ".fetched")) != versions.dawnTag) {
			return {};
		}
		const fs::path program = folder / "bin" / fs::path("tint" + str(EditorPlatform::GetExecutableSuffix()));
		std::error_code ec;
		return fs::is_regular_file(program, ec) ? program.generic_string() : str();
	}

} // namespace Shalltear::WebToolchain
