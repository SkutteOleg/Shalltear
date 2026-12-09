#include "HostLibrary.h"

namespace Shalltear::CSharpImpl {

	// iOS links NativeAOT game scripts statically into the player executable
	str GetPlayerLibraryName() {
		return {};
	}

	str FindPlayerLibrary(const str&) {
		return {};
	}

} // namespace Shalltear::CSharpImpl
