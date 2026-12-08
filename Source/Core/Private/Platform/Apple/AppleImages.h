#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::Platform {

	void* GetFirstLoadedImage();
	void* GetImageOfHandle(void* handle, const str& path);

} // namespace Shalltear::Platform
