#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::UI {

	inline constexpr int MAX_FONT_PNG_SIDE = 1024;

	// straight RGBA8, top row 1st
	bool DecodeFontPNG(std::span<const u8> file, Vector<u8>& outRGBA, Vec2I& outSize);

} // namespace Shalltear::UI
