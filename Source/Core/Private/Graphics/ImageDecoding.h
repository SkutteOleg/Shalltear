#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::ImageDecoding {

	bool DecodePNG(std::span<const u8> file, ImageEncoding::ImagePixels format, Vector<u8>& outPixels, Vec2I& outSize);

} // namespace Shalltear::ImageDecoding
