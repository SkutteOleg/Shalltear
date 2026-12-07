#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::BuildProfileInternal {

	// triple's static packages (this commit 1st -> Release -> name)
	SHALLTEAR_EDITOR_API str ChooseStaticSibling(std::span<const str> candidates, std::string_view targetTriple, std::string_view commit);

	SHALLTEAR_EDITOR_API str FindPackagedFlavor(const str& folder, std::string_view targetTriple);

	SHALLTEAR_EDITOR_API str FindPackagedWebFlavor(const str& sdkRoot, std::string_view targetTriple);

} // namespace Shalltear::BuildProfileInternal
