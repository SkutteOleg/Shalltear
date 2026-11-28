#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear {

	// formats stored by an import (BC on desktop, ASTC/E5B9G9R9 on mobile)
	enum class TextureFamily : u8 {
		Desktop = 0,
		Mobile,
	};

} // namespace Shalltear
