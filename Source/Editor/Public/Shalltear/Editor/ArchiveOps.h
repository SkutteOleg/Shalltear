#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <atomic>

namespace Shalltear::ArchiveOps {

	SHALLTEAR_EDITOR_API bool ExtractZip(const str& archive, const str& target, const std::atomic<bool>* cancel, str& outError);

} // namespace Shalltear::ArchiveOps
