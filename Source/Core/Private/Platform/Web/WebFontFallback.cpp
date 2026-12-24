#include "UI/SystemFontFallback.h"

namespace Shalltear::UI {

	struct SystemFontFallback::Impl {};

	SystemFontFallback::~SystemFontFallback() {
	}

	const SystemFontFile* SystemFontFallback::Find(u32, u16, bool, u32) {
		return nullptr;
	}

} // namespace Shalltear::UI
