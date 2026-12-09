#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear::iOSXcodeProject {

	struct LinkManifest {
		Vector<str> objects;
		Vector<str> forceLoadLibraries;
		Vector<str> libraries;
		Vector<str> frameworks;
		Vector<str> extraLinkerFlags;
	};

	struct ExportOptions {
		str projectName;
		str executableName;
		str bundleId;
		str version;
		u32 buildNumber = 1;
		str minimumVersion = "17.0";
		str teamId;
		str signingIdentity;
		bool isSimulator = false;

		str outputDirectory;
		str infoPlistPath;
		Vector<str> sourceFiles;
		Vector<str> resourcePaths;
		str appIconCatalogPath;
		LinkManifest link;
	};

	// deterministic 24-hex-char Xcode object identifier derived from a stable key
	SHALLTEAR_EDITOR_API str MakeObjectId(std::string_view key);

	// extracts objects, force-loaded libs, static libs, and frameworks from CMake's Ninja file
	SHALLTEAR_EDITOR_API bool ParseNinjaLinkManifest(const str& ninjaFile, const str& intermediateDir,
													 std::string_view targetOutputName, LinkManifest& out);

	// writes <outputDirectory>/<projectName>.xcodeproj (+ shared scheme)
	SHALLTEAR_EDITOR_API bool ExportXcodeProject(const ExportOptions& options, str& outProjectPath, str& outError);

} // namespace Shalltear::iOSXcodeProject
