#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "ToolArchives.h"

#include <string_view>

namespace Shalltear::WebToolchain {

	inline constexpr std::string_view VersionsInCheckout = "CMake/Toolchains/WebVersions.json";
	inline constexpr std::string_view VersionsInSDK = "Lib/cmake/Shalltear/Toolchains/WebVersions.json";
	inline constexpr std::string_view FetchCommand = "python Scripts/fetch_prebuilt.py --toolchain --web";
	inline constexpr std::string_view FetchToolsAction = "web-fetch-tools";

	enum class Tool : u8 {
		Emscripten,
		Node,
		Python,
		Tint,
		Bindings
	};

	struct HostArchive {
		ToolArchives::Archive archive;
		u64 kept = 0;
	};

	struct Versions {
		str emscripten;
		str node;
		str python;
		str dawnTag;
		i32 chrome = 0;
		i32 firefox = 0;
		i32 safari = 0;
		HostArchive emscriptenArchive;
		HostArchive nodeArchive;
		HostArchive pythonArchive;
		HostArchive tintArchive;
		HostArchive bindingsArchive;
		ToolArchives::Archive dawnLicense;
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
		str source;
		str error;
		Vector<str> notes;
		Vector<Found> tools;

		const Found* Get(Tool tool) const;
		bool IsComplete() const;
	};

	struct DiscoveryOptions {
		str folderSetting;
		str cacheRoot;
		str checkoutRoot;
		str emsdk;
	};

	SHALLTEAR_EDITOR_API bool ParseVersions(std::string_view json, Versions& out, str& error);

	SHALLTEAR_EDITOR_API bool ParseVersions(std::string_view json, std::string_view host, Versions& out, str& error);

	SHALLTEAR_EDITOR_API void SetCheckout(const str& checkout);

	SHALLTEAR_EDITOR_API str FindCheckout();

	SHALLTEAR_EDITOR_API bool LoadVersions(Versions& out, str& outCheckout, str& error);

	SHALLTEAR_EDITOR_API str FloorText(const Versions& versions);

	SHALLTEAR_EDITOR_API str FloorText();

	SHALLTEAR_EDITOR_API std::string_view GetToolName(Tool tool);

	SHALLTEAR_EDITOR_API str GetRequiredVersion(const Versions& versions, Tool tool);

	SHALLTEAR_EDITOR_API const HostArchive& GetArchive(const Versions& versions, Tool tool);

	SHALLTEAR_EDITOR_API str GetProgram(Tool tool);

	SHALLTEAR_EDITOR_API str GetCacheRoot();

	SHALLTEAR_EDITOR_API DiscoveryOptions GetDefaultDiscovery(const str& checkout);

	// root: each tool at <tool>/<version>, as External/Prebuilt/web
	SHALLTEAR_EDITOR_API Discovery Discover(const Versions& versions, const str& root);

	SHALLTEAR_EDITOR_API Discovery Discover(const Versions& versions, const DiscoveryOptions& options);

	SHALLTEAR_EDITOR_API Discovery DiscoverTools();

	SHALLTEAR_EDITOR_API Discovery DiscoverInCheckout();

	// empty unless fetched at versions' tag
	SHALLTEAR_EDITOR_API str FindTint(const Versions& versions, const str& checkout);

	SHALLTEAR_EDITOR_API str FindTint(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str Describe(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str DescribeMissing(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str FindPython(const Discovery& discovery);

	SHALLTEAR_EDITOR_API Vector<Tool> GetMissingTools(const Discovery& discovery);

	SHALLTEAR_EDITOR_API ToolArchives::Item MakeItem(const Versions& versions, Tool tool, const str& root);

	SHALLTEAR_EDITOR_API bool WriteEmscriptenConfig(const Versions& versions, const str& root, str& error);

	SHALLTEAR_EDITOR_API void SetBatchMode(bool batch);

	SHALLTEAR_EDITOR_API bool IsBatchMode();

} // namespace Shalltear::WebToolchain
