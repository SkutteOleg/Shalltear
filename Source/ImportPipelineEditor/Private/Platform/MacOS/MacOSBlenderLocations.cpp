#include "BlendImport.h"

#include <cstdlib>
#include <filesystem>

namespace Shalltear::BlendImport {

	std::string_view GetExecutableName() {
		return "blender";
	}

	void AppendInstallLocations(Vector<str>& out) {
		const char* path = std::getenv("PATH");
		AppendPathEntries(path ? std::string_view(path) : std::string_view(), ':', out);
		out.push_back("/Applications/Blender.app/Contents/MacOS/Blender");
		out.push_back("/opt/homebrew/bin/blender");
		out.push_back("/usr/local/bin/blender");

		const char* home = std::getenv("HOME");
		if (home && *home) {
			const std::filesystem::path homeFolder(home);
			out.push_back((homeFolder / "Applications/Blender.app/Contents/MacOS/Blender").generic_string());
			out.push_back(
				(homeFolder / "Library/Application Support/Steam/steamapps/common/Blender/Blender.app/Contents/MacOS/Blender").generic_string());
			AppendSteamLibraries(homeFolder / "Library/Application Support/Steam", out);
		}
	}

} // namespace Shalltear::BlendImport
