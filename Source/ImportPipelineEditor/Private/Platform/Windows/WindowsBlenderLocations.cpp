#include "BlendImport.h"

#include "Shalltear/Core/StringUtil.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shlwapi.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iterator>

namespace Shalltear::BlendImport {

	namespace {

		namespace fs = std::filesystem;

		str Variable(const wchar_t* name) {
			const DWORD length = ::GetEnvironmentVariableW(name, nullptr, 0);
			if (length == 0) {
				return {};
			}
			std::wstring value(length, L'\0');
			value.resize(::GetEnvironmentVariableW(name, value.data(), length));
			return StringUtil::WideToUTF8(value);
		}

		str AssociatedFolder() {
			wchar_t executable[MAX_PATH * 4] = {};
			DWORD length = static_cast<DWORD>(std::size(executable));
			if (::AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOTRUNCATE, ASSOCSTR_EXECUTABLE, L".blend", L"open", executable, &length) != S_OK) {
				return {};
			}
			return fs::path(executable).parent_path().generic_string();
		}

		Vector<u32> VersionParts(std::string_view name) {
			Vector<u32> parts{GetMemoryResource(MemTag::Asset)};
			u32 value = 0;
			bool inNumber = false;
			for (char c : name) {
				if (c >= '0' && c <= '9') {
					value = value * 10 + static_cast<u32>(c - '0');
					inNumber = true;
				} else if (inNumber) {
					parts.push_back(value);
					value = 0;
					inNumber = false;
				}
			}
			if (inNumber) {
				parts.push_back(value);
			}
			return parts;
		}

	} // anonymous namespace

	std::string_view GetExecutableName() {
		return "blender.exe";
	}

	void AppendInstallLocations(Vector<str>& out) {
		if (const str associated = AssociatedFolder(); !associated.empty()) {
			out.push_back((fs::path(associated) / "blender.exe").generic_string());
		}
		AppendPathEntries(Variable(L"PATH"), ';', out);

		if (const str programFiles = Variable(L"ProgramFiles"); !programFiles.empty()) {
			Vector<fs::path> installs{GetMemoryResource(MemTag::Asset)};
			std::error_code ec;
			for (fs::directory_iterator it(fs::path(programFiles) / "Blender Foundation", ec), end; !ec && it != end; it.increment(ec)) {
				if (it->is_directory(ec)) {
					installs.push_back(it->path());
				}
			}
			std::sort(installs.begin(), installs.end(), [](const fs::path& a, const fs::path& b) {
				return VersionParts(a.filename().string()) > VersionParts(b.filename().string());
			});
			for (const fs::path& install : installs) {
				out.push_back((install / "blender.exe").generic_string());
			}
		}

		if (const str programFilesX86 = Variable(L"ProgramFiles(x86)"); !programFilesX86.empty()) {
			AppendSteamLibraries(fs::path(programFilesX86) / "Steam", out);
		}
	}

} // namespace Shalltear::BlendImport
