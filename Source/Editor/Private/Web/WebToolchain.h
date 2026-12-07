#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear::WebToolchain {

	inline constexpr std::string_view VersionsInCheckout = "CMake/Toolchains/WebVersions.json";
	inline constexpr std::string_view FetchCommand = "python Scripts/fetch_prebuilt.py --toolchain --web";

	struct Versions {
		str emscripten;
		str node;
		str python;
		str dawnTag;
		i32 chrome = 0;
		i32 firefox = 0;
		i32 safari = 0;
	};

	enum class Tool : u8 {
		Emscripten,
		Node,
		Python,
		Tint,
		Bindings
	};

	enum class Status : u8 {
		Missing,
		WrongVersion,
		Found
	};

	struct Found {
		Tool tool = Tool::Emscripten;
		Status status = Status::Missing;
		str required;
		str version;
		str folder;
	};

	struct SHALLTEAR_EDITOR_API Discovery {
		str root;
		str error;
		Vector<Found> tools;

		const Found* Get(Tool tool) const;
		bool IsComplete() const;
	};

	SHALLTEAR_EDITOR_API bool ParseVersions(std::string_view json, Versions& out, str& error);

	SHALLTEAR_EDITOR_API void SetCheckout(const str& checkout);

	SHALLTEAR_EDITOR_API str FindCheckout();

	SHALLTEAR_EDITOR_API bool LoadVersions(Versions& out, str& outCheckout, str& error);

	SHALLTEAR_EDITOR_API str FloorText(const Versions& versions);

	SHALLTEAR_EDITOR_API str FloorText();

	// empty unless fetched at versions' tag
	SHALLTEAR_EDITOR_API str FindTint(const Versions& versions, const str& checkout);

	SHALLTEAR_EDITOR_API std::string_view GetToolName(Tool tool);

	// root: checkout's External/Prebuilt/web
	SHALLTEAR_EDITOR_API Discovery Discover(const Versions& versions, const str& root);

	SHALLTEAR_EDITOR_API Discovery DiscoverInCheckout();

	SHALLTEAR_EDITOR_API str Describe(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str DescribeMissing(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str FindPython(const Discovery& discovery);

} // namespace Shalltear::WebToolchain
