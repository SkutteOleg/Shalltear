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
		out.push_back("/snap/bin/blender");
		out.push_back("/var/lib/flatpak/exports/bin/org.blender.Blender");

		const char* home = std::getenv("HOME");
		if (home && *home) {
			const std::filesystem::path homeFolder(home);
			out.push_back((homeFolder / ".local/share/flatpak/exports/bin/org.blender.Blender").generic_string());
			AppendSteamLibraries(homeFolder / ".local/share/Steam", out);
			AppendSteamLibraries(homeFolder / ".steam/steam", out);
		}
	}

} // namespace Shalltear::BlendImport
