#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>

namespace Shalltear::WebShaderTranslator {

	// false when Tint isn't found or WGSL has another translator
	SHALLTEAR_EDITOR_API bool Install();

	SHALLTEAR_EDITOR_API void Uninstall();

	SHALLTEAR_EDITOR_API bool Translate(std::span<const u8> spirv, Vector<u8>& outWGSL, str& outError);

} // namespace Shalltear::WebShaderTranslator
