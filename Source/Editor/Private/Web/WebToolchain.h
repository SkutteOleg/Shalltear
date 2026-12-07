#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear::WebToolchain {

	inline constexpr std::string_view VersionsInCheckout = "CMake/Toolchains/WebVersions.json";

	struct Versions {
		str emscripten;
		str node;
		str python;
		str dawnTag;
	};

	SHALLTEAR_EDITOR_API bool ParseVersions(std::string_view json, Versions& out, str& error);

	SHALLTEAR_EDITOR_API void SetCheckout(const str& checkout);

	SHALLTEAR_EDITOR_API str FindCheckout();

	SHALLTEAR_EDITOR_API bool LoadVersions(Versions& out, str& outCheckout, str& error);

	// empty unless fetched at versions' tag
	SHALLTEAR_EDITOR_API str FindTint(const Versions& versions, const str& checkout);

} // namespace Shalltear::WebToolchain
