#include "AsyncCallbackQueue.h"
#include "HostLibrary.h"

namespace Shalltear::CSharpImpl {

	// iOS links NativeAOT game scripts statically into the player executable
	str GetPlayerLibraryName() {
		return {};
	}

	str FindPlayerLibrary(const str&) {
		return {};
	}

	void PumpPlatformAsync() {
	}

	void ClearPlatformAsync() {
	}

} // namespace Shalltear::CSharpImpl
