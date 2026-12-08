#include "AsyncCallbackQueue.h"
#include "HostLibrary.h"

#include "Shalltear/Core/FileSystem.h"

#include <filesystem>

namespace Shalltear::CSharpImpl {

	str GetPlayerLibraryName() {
		return "GameScripts" + str(GetSharedLibrarySuffix());
	}

	str FindPlayerLibrary(const str& name) {
		const str library = FileSystem::GetExecutablePath().GetDirectory() + "/" + name;
		std::error_code ec;
		return std::filesystem::is_regular_file(std::filesystem::path(library), ec) ? library : str();
	}

	void PumpPlatformAsync() {
	}

	void ClearPlatformAsync() {
	}

} // namespace Shalltear::CSharpImpl
