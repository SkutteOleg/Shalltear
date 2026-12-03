#include "Platform/Process.h"

#include "Platform/Android/AndroidProcess.h"

#include "Platform/Android/AndroidBridge.h"

#include <algorithm>
#include <cstring>
#include <format>

#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>

namespace Shalltear::Platform {

	namespace {

		// logger drops what is past ~4 KB of a line
		constexpr size_t SYSTEM_LOG_PART = 4000;

		str& UserDataDirectory() {
			static str directory;
			return directory;
		}

		int ToPriority(LogLevel level) {
			switch (level) {
			case LogLevel::Trace:
				return ANDROID_LOG_VERBOSE;
			case LogLevel::Debug:
				return ANDROID_LOG_DEBUG;
			case LogLevel::Info:
				return ANDROID_LOG_INFO;
			case LogLevel::Warn:
				return ANDROID_LOG_WARN;
			case LogLevel::Error:
				return ANDROID_LOG_ERROR;
			case LogLevel::Fatal:
				return ANDROID_LOG_FATAL;
			default:
				return ANDROID_LOG_INFO;
			}
		}

	} // anonymous namespace

	bool HasSystemLog() {
		return true;
	}

	void WriteSystemLog(LogLevel level, std::string_view line) {
		const int priority = ToPriority(level);
		size_t at = 0;
		do {
			const size_t cut = std::min(line.size(), at + SYSTEM_LOG_PART);
			size_t end = cut;
			while (end < line.size() && end > at && (static_cast<u8>(line[end]) & 0xC0) == 0x80) {
				--end;
			}
			if (end == at) {
				end = cut;
			}
			const str part(line.substr(at, end - at));
			::__android_log_write(priority, "Shalltear", part.c_str());
			at = end;
		} while (at < line.size());
	}

	void WriteFatalSystemLog(std::string_view line) {
		WriteSystemLog(LogLevel::Fatal, line);
		str image;
		const str buildId = GetImageBuildId(image);
		const size_t slash = image.find_last_of("/!");
		WriteSystemLog(LogLevel::Fatal, std::format("[Android] {} build id {}", slash == str::npos ? image : image.substr(slash + 1),
													buildId.empty() ? str("unknown") : buildId));
	}

	str GetImageBuildId(str& image) {
		struct Search {
			ElfW(Addr) address = 0;
			str buildId;
			str image;
		} search;
		search.address = reinterpret_cast<ElfW(Addr)>(&GetImageBuildId);
		::dl_iterate_phdr(
			[](dl_phdr_info* info, size_t, void* data) -> int {
				Search& found = *static_cast<Search*>(data);
				bool inside = false;
				for (ElfW(Half) index = 0; index < info->dlpi_phnum && !inside; ++index) {
					const ElfW(Phdr) & segment = info->dlpi_phdr[index];
					const ElfW(Addr) begin = info->dlpi_addr + segment.p_vaddr;
					inside = segment.p_type == PT_LOAD && found.address >= begin && found.address < begin + segment.p_memsz;
				}
				if (!inside) {
					return 0;
				}
				found.image = info->dlpi_name ? info->dlpi_name : "";
				for (ElfW(Half) index = 0; index < info->dlpi_phnum; ++index) {
					const ElfW(Phdr) & segment = info->dlpi_phdr[index];
					if (segment.p_type != PT_NOTE) {
						continue;
					}
					const u8* at = reinterpret_cast<const u8*>(info->dlpi_addr + segment.p_vaddr);
					const u8* end = at + segment.p_memsz;
					while (at + sizeof(ElfW(Nhdr)) <= end) {
						const auto* note = reinterpret_cast<const ElfW(Nhdr)*>(at);
						const u8* name = at + sizeof(ElfW(Nhdr));
						const u8* desc = name + ((note->n_namesz + 3) & ~3u);
						if (desc + note->n_descsz > end) {
							break;
						}
						if (note->n_type == NT_GNU_BUILD_ID && note->n_namesz == 4 && std::memcmp(name, "GNU", 4) == 0) {
							for (ElfW(Word) byte = 0; byte < note->n_descsz; ++byte) {
								found.buildId += std::format("{:02x}", desc[byte]);
							}
							return 1;
						}
						at = desc + ((note->n_descsz + 3) & ~3u);
					}
				}
				return 1;
			},
			&search);
		image = search.image;
		return search.buildId;
	}

	void SetUserDataDirectory(const str& directory) {
		UserDataDirectory() = directory;
	}

	str GetExecutablePath() {
		// /proc/self/exe = app_process in an app
		Dl_info info{};
		if (::dladdr(reinterpret_cast<const void*>(&GetExecutablePath), &info) == 0 || !info.dli_fname) {
			return {};
		}
		return info.dli_fname;
	}

	str GetUserDataDirectory() {
		return UserDataDirectory();
	}

	str GetUserHomeDirectory() {
		return {};
	}

	str GetUserPicturesDirectory() {
		return {};
	}

	str GetUserLanguage() {
		AAssetManager* assets = static_cast<AAssetManager*>(Android::GetAssetManager());
		if (!assets) {
			return {};
		}
		AConfiguration* configuration = ::AConfiguration_new();
		::AConfiguration_fromAssetManager(configuration, assets);
		char language[2]{};
		char country[2]{};
		::AConfiguration_getLanguage(configuration, language);
		::AConfiguration_getCountry(configuration, country);
		::AConfiguration_delete(configuration);
		if (!language[0]) {
			return {};
		}
		str code(language, 2);
		if (country[0]) {
			code.push_back('-');
			code.append(country, 2);
		}
		return code;
	}

	bool RunProcessCapture(const str&, std::span<const str>, str& outOutput, i32& outExitCode) {
		outOutput.clear();
		outExitCode = -1;
		return false;
	}

	bool SupportsBackgroundThreads() {
		return true;
	}

	u32 GetMaxJobWorkerCount() {
		return 0;
	}

	bool IsExternallyPaced() {
		return false;
	}

	void RunMainLoop(bool (*step)(void*), void (*onExit)(int, void*), void* user) {
		while (step && step(user)) {
		}
		if (onExit) {
			onExit(0, user);
		}
	}

} // namespace Shalltear::Platform
