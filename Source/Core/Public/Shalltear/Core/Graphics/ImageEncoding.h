#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::ImageEncoding {

	enum class ImagePixels : u8 {
		Gray8,
		Gray16,
		RGBA8,
	};

	// rgba8 rows top first, appended to out
	SHALLTEAR_CORE_API bool EncodePNG(std::span<const u8> rgba8, Vec2I size, Vector<u8>& out);
	// Gray16 as u16 in this machine's byte order
	SHALLTEAR_CORE_API bool EncodePNG(std::span<const u8> pixels, Vec2I size, ImagePixels format, Vector<u8>& out);
	// tools only (false in a player), rows top first
	SHALLTEAR_CORE_API bool DecodePNG(std::span<const u8> file, ImagePixels format, Vector<u8>& outPixels, Vec2I& outSize);

} // namespace Shalltear::ImageEncoding
