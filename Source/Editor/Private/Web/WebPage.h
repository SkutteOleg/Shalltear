#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::WebPage {

	inline constexpr std::string_view TemplateFolder = "engine://Templates/Web";
	inline constexpr std::string_view LoaderScript = "ShalltearLoader.js";
	inline constexpr std::string_view IsolationScript = "isolation.js";
	inline constexpr std::string_view BuildsFolder = "Build";

	struct BuildFile {
		str name;
		u64 size = 0;
		u64 hash = 0;
	};

	struct PageValues {
		str title;
		str buildFolder;
		str moduleName;
		str families;
		str floor;
		bool isolationWorker = true;
		bool dataCaching = true;
		bool icons = false;
		Vec2I fixedAspect;
		Vector<BuildFile> downloads{GetMemoryResource(MemTag::Editor)};
	};

	SHALLTEAR_EDITOR_API bool CheckTemplate(std::string_view page, std::string_view name, str& outError);

	SHALLTEAR_EDITOR_API bool Fill(std::string_view page, const PageValues& values, str& out, str& outError);

	SHALLTEAR_EDITOR_API str HeadersFile();

	SHALLTEAR_EDITOR_API str Manifest(std::string_view title, bool icons);

	SHALLTEAR_EDITOR_API bool HashFolder(const str& folder, str& outId, Vector<BuildFile>& outFiles, str& outError);

	SHALLTEAR_EDITOR_API bool PlaceBuild(const str& builds, const str& staging, str& outId, Vector<BuildFile>& outFiles, u32& outOlder, str& outError,
										 bool keepPreviousBuilds = true);

	SHALLTEAR_EDITOR_API bool StageTemplateAssets(const str& templateDir, const str& outputDir, str& outError);

	SHALLTEAR_EDITOR_API str WithoutIncludeComments(std::string_view script);

	SHALLTEAR_EDITOR_API void CheckArtifact(const str& output, const PageValues& values, std::span<const str> machinePaths, Vector<str>& outProblems);

	SHALLTEAR_EDITOR_API Vector<str> CustomSectionNames(std::string_view module);

	SHALLTEAR_EDITOR_API bool WriteCompressedCopies(const str& node, const str& scratch, std::span<const str> files, str& outError);

} // namespace Shalltear::WebPage
