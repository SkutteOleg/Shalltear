#include "Platform/TextInputBackend.h"

namespace Shalltear::Platform {

	const TextInputBackend& GetTextInputBackend() {
		static const TextInputBackend backend;
		return backend;
	}

} // namespace Shalltear::Platform
