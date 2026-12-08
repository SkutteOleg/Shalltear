#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>

namespace Shalltear::MetalShaderTranslator {

	SHALLTEAR_EDITOR_API bool Install();

	SHALLTEAR_EDITOR_API void Uninstall();

	SHALLTEAR_EDITOR_API bool Translate(std::span<const u8> spirv, Vector<u8>& outMSL, str& outError);

} // namespace Shalltear::MetalShaderTranslator
