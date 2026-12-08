#include "AsyncCallbackQueue.h"
#include "HostLibrary.h"

namespace Shalltear::CSharpImpl {

	// a package's native libraries need the lib prefix
	str GetPlayerLibraryName() {
		return "libGameScripts.so";
	}

	// a library of the app's package found by name only
	str FindPlayerLibrary(const str& name) {
		return name;
	}

	void PumpPlatformAsync() {
	}

	void ClearPlatformAsync() {
	}

} // namespace Shalltear::CSharpImpl
