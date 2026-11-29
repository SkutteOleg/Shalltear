#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include <span>
#include <string_view>

namespace Shalltear::ScriptLanguageOps {

	inline constexpr std::string_view CppName = "C++";

	struct Language {
		str name;
		str packageName;
	};

	SHALLTEAR_EDITOR_API void ListLanguages(std::span<const PackageOps::PackageManifest> catalogue, Vector<Language>& out);

	// a choice has bit i set for languages[i]
	SHALLTEAR_EDITOR_API void ListChoices(u32 languageCount, Vector<u32>& out);

	SHALLTEAR_EDITOR_API str DescribeChoice(std::span<const Language> languages, u32 choice);

	SHALLTEAR_EDITOR_API u32 ChoiceOf(std::span<const Language> languages, std::span<const str> names);

	SHALLTEAR_EDITOR_API void NamesOf(std::span<const Language> languages, u32 choice, Vector<str>& out);

	// as stored for mounted project (session may differ until restart)
	SHALLTEAR_EDITOR_API u32 GetProjectChoice(std::span<const Language> languages);

	struct LanguageChange {
		Vector<str> written;
		bool restart = false;
	};

	SHALLTEAR_EDITOR_API bool SetProjectChoice(std::span<const PackageOps::PackageManifest> catalogue, std::span<const Language> languages, u32 choice,
											   const ScriptProjectOps::ScaffoldOptions& scaffold, LanguageChange& out);

} // namespace Shalltear::ScriptLanguageOps
