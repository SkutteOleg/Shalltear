#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

namespace Shalltear::EditorPlatform {

	// packages (.app, .xcodeproj, .dSYM) are directories on disk that Finder must select rather than open/launch
	SHALLTEAR_EDITOR_API bool ShouldSelectInFinder(const str& path, bool isDirectory);

} // namespace Shalltear::EditorPlatform
