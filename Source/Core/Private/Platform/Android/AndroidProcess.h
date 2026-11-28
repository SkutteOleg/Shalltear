#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::Platform {

	void SetUserDataDirectory(const str& directory);

	// GNU build id of this code's image (image = its path)
	str GetImageBuildId(str& image);

} // namespace Shalltear::Platform
