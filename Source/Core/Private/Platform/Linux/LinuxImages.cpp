#include "Platform/LinuxKernel/LinuxImages.h"

#include "Platform/Library.h"

#include <dlfcn.h>
#include <link.h>

namespace Shalltear::Platform {

	void* GetExecutableImage() {
		return GetFirstLoadedImage();
	}

	void* GetImageOfHandle(void* handle, const str&) {
		link_map* map = nullptr;
		if (::dlinfo(handle, RTLD_DI_LINKMAP, &map) != 0 || !map) {
			return nullptr;
		}
		return ImageBaseOf(map->l_ld);
	}

} // namespace Shalltear::Platform
