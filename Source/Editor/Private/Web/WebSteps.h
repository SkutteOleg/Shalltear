#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear::WebSteps {

	inline constexpr std::string_view TemplateFolder = "engine://Templates/Web";
	inline constexpr std::string_view StartScript = "ShalltearStart.js";

	void Register();

	// families: texture family names, space separated
	SHALLTEAR_EDITOR_API bool FillPage(std::string_view page, std::string_view title, std::string_view moduleName, std::string_view families, str& out,
									   str& outError);

} // namespace Shalltear::WebSteps
