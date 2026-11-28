#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::Platform {

	void* GetFirstLoadedImage();

	// null when handle's image isn't found
	void* GetImageOfHandle(void* handle, const str& openedPath);

} // namespace Shalltear::Platform
