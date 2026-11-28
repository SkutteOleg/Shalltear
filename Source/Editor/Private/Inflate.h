#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>

namespace Shalltear::Inflate {

	// raw deflate (no zlib header), output sized to exact inflated length
	SHALLTEAR_EDITOR_API bool Raw(std::span<const u8> input, std::span<u8> output, str& error);

} // namespace Shalltear::Inflate
