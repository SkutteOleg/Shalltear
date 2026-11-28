#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidGradle {

	inline constexpr std::string_view TemplateFolder = "engine://Android/Gradle";
	inline constexpr std::string_view UserFolder = "Android";
	inline constexpr std::string_view StarterFile = "Android/dependencies.gradle.kts";
	inline constexpr std::string_view StarterMarker = "Library/Android/GradleStarter";

	struct Input {
		str projectName;
		str packageName;
		str abi;
		u32 versionCode = 0;
		str versionName;
		i32 minAPI = 0;
		i32 targetAPI = 0;
		str buildToolsVersion;
		str pluginVersion;
		str gradleURL;
		str gradleSHA256;
		// as written in the build files (absolute or relative to the app)
		str manifest;
		str libraries;
		str assets;
		str resources;
		str userFolder;
		Vector<str> jars;
	};

	struct File {
		str path;
		str text;
	};

	SHALLTEAR_EDITOR_API str QuoteKotlin(std::string_view text);

	SHALLTEAR_EDITOR_API bool Render(const Input& input, std::span<const File> templates, Vector<File>& out, str& error);

	SHALLTEAR_EDITOR_API bool ReadTemplates(Vector<File>& out, str& error);

	SHALLTEAR_EDITOR_API bool WriteFiles(const str& folder, std::span<const File> files, str& error);

	// once per project (a deleted starter isn't written again)
	SHALLTEAR_EDITOR_API bool WriteStarter(const str& projectRoot);

	SHALLTEAR_EDITOR_API str GetTask(bool bundle, std::string_view configuration);

	SHALLTEAR_EDITOR_API str GetOutputPath(const str& folder, bool bundle, std::string_view configuration);

	// passwords in variables only, as for apksigner
	SHALLTEAR_EDITOR_API AndroidSigning::Command MakeCommand(const AndroidTools& tools, const str& folder, std::string_view task, const AndroidSigning::Key& key);

	struct Issue {
		BuildIssueSeverity severity = BuildIssueSeverity::Error;
		str file;
		u32 line = 0;
		str message;
	};

	SHALLTEAR_EDITOR_API void ParseOutput(std::span<const str> lines, Vector<Issue>& out);

	class SHALLTEAR_EDITOR_API Build {
	public:
		bool Start(const AndroidSigning::Command& command, const str& folder);
		bool Pump(i32& exitCode);
		void Kill();
		const Vector<str>& GetLines() const { return _lines; }
		bool IsRunning() const { return _process.IsRunning(); }
	private:
		ChildProcess _process;
		Vector<str> _lines;
	};

} // namespace Shalltear::AndroidGradle
