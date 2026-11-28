#include "Platform/LinuxKernel/LinuxImages.h"

#include "Platform/Library.h"

#include <string_view>
#include <vector>

#include <dlfcn.h>
#include <link.h>

namespace Shalltear::Platform {

	namespace {

		struct LoadedImage {
			str path;
			const void* address = nullptr;
		};

		int CollectImage(dl_phdr_info* info, size_t, void* user) {
			if (!info->dlpi_name || !*info->dlpi_name) {
				return 0;
			}
			for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
				const ElfW(Phdr) & header = info->dlpi_phdr[i];
				if (header.p_type == PT_LOAD) {
					static_cast<std::vector<LoadedImage>*>(user)->push_back(
						{info->dlpi_name, reinterpret_cast<const void*>(info->dlpi_addr + header.p_vaddr)});
					break;
				}
			}
			return 0;
		}

		std::string_view FileNameOf(std::string_view path) {
			const size_t slash = path.find_last_of('/');
			return slash == std::string_view::npos ? path : path.substr(slash + 1);
		}

		// linker makes 1 handle per image
		bool OpensAs(const char* name, void* handle) {
			void* found = ::dlopen(name, RTLD_NOW | RTLD_NOLOAD);
			if (!found) {
				return false;
			}
			::dlclose(found);
			return found == handle;
		}

	} // anonymous namespace

	void* GetExecutableImage() {
		// 1st image = app_process in an app
		return ImageBaseOf(reinterpret_cast<const void*>(&GetExecutableImage));
	}

	void* GetImageOfHandle(void* handle, const str& openedPath) {
		std::vector<LoadedImage> images;
		::dl_iterate_phdr(CollectImage, &images);

		const str wanted(FileNameOf(openedPath));
		for (auto image = images.rbegin(); image != images.rend(); ++image) {
			if (FileNameOf(image->path) != wanted) {
				continue;
			}
			// system library's path = outside app's linker namespace (name only)
			if (OpensAs(image->path.c_str(), handle) || OpensAs(wanted.c_str(), handle)) {
				return ImageBaseOf(image->address);
			}
		}
		for (auto image = images.rbegin(); image != images.rend(); ++image) {
			if (FileNameOf(image->path) != wanted && OpensAs(image->path.c_str(), handle)) {
				return ImageBaseOf(image->address);
			}
		}
		return nullptr;
	}

} // namespace Shalltear::Platform
