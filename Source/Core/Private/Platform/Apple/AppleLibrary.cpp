#include "Platform/Library.h"

#include "Platform/Apple/AppleImages.h"
#include "Platform/Process.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sys/file.h>
#include <unistd.h>

namespace Shalltear::Platform {

	namespace {

		struct Image {
			const u8* begin = nullptr;
			const u8* end = nullptr;
			str path;
		};

		bool SameHandle(void* a, void* b) {
			if (!a || !b) {
				return false;
			}
			// low 2 bits of Apple dlopen handles encode RTLD_LOCAL/flags
			return (reinterpret_cast<std::uintptr_t>(a) & ~std::uintptr_t(3)) ==
				   (reinterpret_cast<std::uintptr_t>(b) & ~std::uintptr_t(3));
		}

		bool ComputeMachOSpan(const mach_header* rawHeader, intptr_t slide, const u8*& outBegin, const u8*& outEnd) {
			if (!rawHeader || rawHeader->magic != MH_MAGIC_64) {
				return false;
			}
			const auto* header = reinterpret_cast<const mach_header_64*>(rawHeader);
			const auto* command = reinterpret_cast<const load_command*>(header + 1);
			std::uintptr_t low = UINTPTR_MAX;
			std::uintptr_t high = 0;

			for (u32 i = 0; i < header->ncmds; ++i) {
				if (command->cmd == LC_SEGMENT_64) {
					const auto* seg = reinterpret_cast<const segment_command_64*>(command);
					if (std::strcmp(seg->segname, "__PAGEZERO") != 0 && seg->vmsize > 0) {
						const std::uintptr_t start = static_cast<std::uintptr_t>(static_cast<intptr_t>(seg->vmaddr) + slide);
						const std::uintptr_t finish = start + static_cast<std::uintptr_t>(seg->vmsize);
						if (start < low) {
							low = start;
						}
						if (finish > high) {
							high = finish;
						}
					}
				}
				command = reinterpret_cast<const load_command*>(reinterpret_cast<const u8*>(command) + command->cmdsize);
			}
			if (low >= high) {
				return false;
			}
			outBegin = reinterpret_cast<const u8*>(rawHeader);
			outEnd = reinterpret_cast<const u8*>(high);
			return outBegin < outEnd;
		}

		bool ComputeSpanWithoutSlide(const mach_header* rawHeader, const u8*& outBegin, const u8*& outEnd) {
			if (!rawHeader || rawHeader->magic != MH_MAGIC_64) {
				return false;
			}
			const auto* header = reinterpret_cast<const mach_header_64*>(rawHeader);
			const auto* command = reinterpret_cast<const load_command*>(header + 1);
			// derive slide from __TEXT segment matching rawHeader address
			intptr_t slide = 0;
			bool foundText = false;
			for (u32 i = 0; i < header->ncmds; ++i) {
				if (command->cmd == LC_SEGMENT_64) {
					const auto* seg = reinterpret_cast<const segment_command_64*>(command);
					if (std::strcmp(seg->segname, "__TEXT") == 0) {
						slide = reinterpret_cast<intptr_t>(rawHeader) - static_cast<intptr_t>(seg->vmaddr);
						foundText = true;
						break;
					}
				}
				command = reinterpret_cast<const load_command*>(reinterpret_cast<const u8*>(command) + command->cmdsize);
			}
			if (!foundText) {
				return false;
			}
			return ComputeMachOSpan(rawHeader, slide, outBegin, outEnd);
		}

		Image FindImageByBase(const void* imageBase) {
			Image out;
			if (!imageBase) {
				return out;
			}
			const u32 count = ::_dyld_image_count();
			for (u32 i = 0; i < count; ++i) {
				const mach_header* header = ::_dyld_get_image_header(i);
				if (header != imageBase) {
					continue;
				}
				const u8* begin = nullptr;
				const u8* end = nullptr;
				if (ComputeMachOSpan(header, ::_dyld_get_image_vmaddr_slide(i), begin, end)) {
					out.begin = begin;
					out.end = end;
					if (const char* name = ::_dyld_get_image_name(i)) {
						out.path = name;
					}
				}
				return out;
			}
			// fallback for dyld shared cache images not returned in _dyld_image_count
			const u8* begin = nullptr;
			const u8* end = nullptr;
			if (ComputeSpanWithoutSlide(static_cast<const mach_header*>(imageBase), begin, end)) {
				out.begin = begin;
				out.end = end;
				Dl_info info{};
				if (::dladdr(imageBase, &info) != 0 && info.dli_fname) {
					out.path = info.dli_fname;
				}
			}
			return out;
		}

		struct OpenedLibrary {
			void* base = nullptr;
			void* handle = nullptr;
			u32 references = 0;
		};

		struct ClaimedFile {
			str path;
			int descriptor = -1;
		};

		struct LibraryTable {
			std::mutex mutex;
			std::vector<OpenedLibrary> opened;
			std::vector<ClaimedFile> claimed;
		};

		LibraryTable& GetTable() {
			static LibraryTable table;
			return table;
		}

		// null unless image itself defines name (dependencies searched by dlsym too)
		void* OwnSymbol(void* handle, const void* imageBase, const char* name) {
			void* symbol = ::dlsym(handle, name);
			return symbol && ImageBaseOf(symbol) == imageBase ? symbol : nullptr;
		}

	} // anonymous namespace

	void* GetFirstLoadedImage() {
		const u32 count = ::_dyld_image_count();
		for (u32 i = 0; i < count; ++i) {
			const mach_header* header = ::_dyld_get_image_header(i);
			if (header && header->filetype == MH_EXECUTE) {
				return const_cast<mach_header*>(header);
			}
		}
		return count > 0 ? const_cast<mach_header*>(::_dyld_get_image_header(0)) : nullptr;
	}

	void* GetExecutableImage() {
		return GetFirstLoadedImage();
	}

	void* GetImageOfHandle(void* handle, const str& path) {
		if (!handle) {
			return nullptr;
		}

		std::error_code ec;
		const std::filesystem::path canonicalWanted =
			path.empty() ? std::filesystem::path() : std::filesystem::weakly_canonical(std::filesystem::path(path), ec);

		const u32 count = ::_dyld_image_count();
		for (u32 i = count; i > 0; --i) {
			const u32 index = i - 1;
			const char* imageName = ::_dyld_get_image_name(index);
			if (!imageName || !*imageName) {
				continue;
			}
			void* probe = ::dlopen(imageName, RTLD_NOLOAD | RTLD_LOCAL);
			if (probe) {
				const bool match = SameHandle(probe, handle);
				::dlclose(probe);
				if (match) {
					return const_cast<mach_header*>(::_dyld_get_image_header(index));
				}
			}
		}

		if (!canonicalWanted.empty()) {
			for (u32 i = count; i > 0; --i) {
				const u32 index = i - 1;
				const char* imageName = ::_dyld_get_image_name(index);
				if (!imageName) {
					continue;
				}
				std::error_code nameEc;
				const std::filesystem::path candidate = std::filesystem::weakly_canonical(std::filesystem::path(imageName), nameEc);
				if (!nameEc && candidate == canonicalWanted) {
					return const_cast<mach_header*>(::_dyld_get_image_header(index));
				}
			}
		}
		return nullptr;
	}

	void* OpenLibrary(const str& utf8Path, str* outError) {
		void* handle = nullptr;
		str opened = utf8Path;
		if (utf8Path.find('/') == str::npos) {
			const str executable = GetExecutablePath();
			const size_t slash = executable.find_last_of('/');
			if (slash != str::npos) {
				const str dir = executable.substr(0, slash + 1);
				opened = dir + utf8Path;
				handle = ::dlopen(opened.c_str(), RTLD_NOW | RTLD_LOCAL);
				if (!handle) {
					opened = dir + "../Frameworks/" + utf8Path;
					handle = ::dlopen(opened.c_str(), RTLD_NOW | RTLD_LOCAL);
				}
			}
		}
		if (!handle) {
			opened = utf8Path;
			handle = ::dlopen(utf8Path.c_str(), RTLD_NOW | RTLD_LOCAL);
		}
		if (!handle) {
			if (outError) {
				const char* reason = ::dlerror();
				*outError = reason ? reason : "unknown error";
			}
			return nullptr;
		}

		void* base = GetImageOfHandle(handle, opened);
		if (!base) {
			::dlclose(handle);
			if (outError) {
				*outError = "loaded image has no address range";
			}
			return nullptr;
		}

		LibraryTable& table = GetTable();
		std::lock_guard lock(table.mutex);
		for (OpenedLibrary& entry : table.opened) {
			if (entry.base == base) {
				++entry.references;
				return base;
			}
		}
		table.opened.push_back({base, handle, 1});
		return base;
	}

	void CloseLibrary(void* imageBase) {
		if (!imageBase) {
			return;
		}
		LibraryTable& table = GetTable();
		void* handle = nullptr;
		{
			std::lock_guard lock(table.mutex);
			for (size_t i = 0; i < table.opened.size(); ++i) {
				OpenedLibrary& entry = table.opened[i];
				if (entry.base != imageBase) {
					continue;
				}
				handle = entry.handle;
				if (--entry.references == 0) {
					table.opened.erase(table.opened.begin() + static_cast<std::ptrdiff_t>(i));
				}
				break;
			}
		}
		if (handle) {
			::dlclose(handle);
		}
	}

	bool ClaimLibraryFile(const str& utf8Path) {
		const int descriptor = ::open(utf8Path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0755);
		if (descriptor < 0) {
			return false;
		}
		if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
			::close(descriptor);
			return false;
		}
		LibraryTable& table = GetTable();
		std::lock_guard lock(table.mutex);
		table.claimed.push_back({utf8Path, descriptor});
		return true;
	}

	void ReleaseLibraryFile(const str& utf8Path) {
		LibraryTable& table = GetTable();
		std::lock_guard lock(table.mutex);
		for (size_t i = 0; i < table.claimed.size(); ++i) {
			if (table.claimed[i].path == utf8Path) {
				::close(table.claimed[i].descriptor);
				table.claimed.erase(table.claimed.begin() + static_cast<std::ptrdiff_t>(i));
				return;
			}
		}
	}

	void* FindSymbol(const void* imageBase, const char* name) {
		if (!imageBase || !name) {
			return nullptr;
		}
		{
			LibraryTable& table = GetTable();
			std::lock_guard lock(table.mutex);
			for (const OpenedLibrary& entry : table.opened) {
				if (entry.base == imageBase) {
					return OwnSymbol(entry.handle, imageBase, name);
				}
			}
		}

		if (imageBase == GetExecutableImage()) {
			void* handle = ::dlopen(nullptr, RTLD_NOW | RTLD_NOLOAD);
			if (!handle) {
				return nullptr;
			}
			void* symbol = OwnSymbol(handle, imageBase, name);
			::dlclose(handle);
			return symbol;
		}

		const Image image = FindImageByBase(imageBase);
		if (!image.begin || image.path.empty()) {
			return nullptr;
		}
		void* handle = ::dlopen(image.path.c_str(), RTLD_NOW | RTLD_NOLOAD);
		if (!handle) {
			return nullptr;
		}
		void* symbol = OwnSymbol(handle, imageBase, name);
		::dlclose(handle);
		return symbol;
	}

	void* ImageBaseOf(const void* address) {
		if (!address) {
			return nullptr;
		}
		Dl_info info{};
		if (::dladdr(address, &info) != 0 && info.dli_fbase) {
			return info.dli_fbase;
		}
		const u32 count = ::_dyld_image_count();
		const auto* target = static_cast<const u8*>(address);
		for (u32 i = 0; i < count; ++i) {
			const mach_header* header = ::_dyld_get_image_header(i);
			const u8* begin = nullptr;
			const u8* end = nullptr;
			if (ComputeMachOSpan(header, ::_dyld_get_image_vmaddr_slide(i), begin, end) && target >= begin && target < end) {
				return const_cast<mach_header*>(header);
			}
		}
		return nullptr;
	}

	ImageSpan GetImageSpan(const void* imageBase) {
		if (!imageBase) {
			return {};
		}
		const Image image = FindImageByBase(imageBase);
		return {image.begin, image.end};
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".dylib";
	}

	str GetSystemLibraryFileName(std::string_view stem) {
		return "lib" + str(stem) + ".dylib";
	}

	std::string_view GetDebugSymbolsSuffix() {
		return {};
	}

} // namespace Shalltear::Platform
