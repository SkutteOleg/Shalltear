#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/TextureFamily.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/CookOps.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear {

	class IBuildTarget;
	struct ResolvedProfile;

	namespace CookFamilies {

		SHALLTEAR_EDITOR_API std::string_view NameOf(TextureFamily family);

		SHALLTEAR_EDITOR_API void Collect(const IBuildTarget* target, const ResolvedProfile* profile, Vector<TextureFamily>& out);

		SHALLTEAR_EDITOR_API str PackageName(TextureFamily family, size_t familyCount);

		struct Package {
			TextureFamily family = TextureFamily::Desktop;
			str path;
			u64 bytes = 0;
			CookOps::CookReport report;
		};

		SHALLTEAR_EDITOR_API bool Write(const CookOps::CookClosure& closure, const CookOps::PakWriteDesc& desc,
										std::span<const TextureFamily> families, const str& folder, Vector<Package>& out, str& outError);

	} // namespace CookFamilies

} // namespace Shalltear
