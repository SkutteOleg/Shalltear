#pragma once

#include "ModelImport.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Types.h"

#include <filesystem>
#include <string_view>

namespace Shalltear {

	struct ImportPreferences {
		SLT_REFLECT_VALUE(ImportPreferences)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_REFLECT_FIELD(blenderPath)
		SLT_END_REFLECT()

		str blenderPath;
	};

	SHALLTEAR_IMPORTPIPELINE_API ModelParseResult ParseBlend(const Path& sourcePhysicalPath, const ModelParseOptions& options = {});

	namespace BlendImport {

		inline constexpr std::string_view PreferencesCategory = "Editor/Import";

		SHALLTEAR_IMPORTPIPELINE_API ImportPreferences* Preferences();

		struct Search {
			str configured;
			// in order, first existing file used
			Vector<str> candidates{GetMemoryResource(MemTag::Asset)};
		};

		SHALLTEAR_IMPORTPIPELINE_API Search GetDefaultSearch();

		SHALLTEAR_IMPORTPIPELINE_API str FindBlender(const Search& search, str& outError);

		struct Conversion {
			str blender;
			str script;
			str source;
			str output;
			u32 timeoutSeconds = 600;
		};

		struct ConversionReport {
			f32 unitScale = 1.0f;
			Vector<str> warnings{GetMemoryResource(MemTag::Asset)};
		};

		SHALLTEAR_IMPORTPIPELINE_API bool Convert(const Conversion& conversion, ConversionReport& outReport, str& outError);

		SHALLTEAR_IMPORTPIPELINE_API void ApplyUnitScale(ModelParseResult& parsed, f32 unitScale);

		SHALLTEAR_IMPORTPIPELINE_API Path GetCacheFolder();

		void RegisterPreferences(const void* owner);

		SHALLTEAR_IMPORTPIPELINE_API void AppendInstallLocations(Vector<str>& out);
		SHALLTEAR_IMPORTPIPELINE_API std::string_view GetExecutableName();

		SHALLTEAR_IMPORTPIPELINE_API void AppendPathEntries(std::string_view value, char separator, Vector<str>& out);
		SHALLTEAR_IMPORTPIPELINE_API void AppendSteamLibraries(const std::filesystem::path& steamRoot, Vector<str>& out);

	} // namespace BlendImport

} // namespace Shalltear
