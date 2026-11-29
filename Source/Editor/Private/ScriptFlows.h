#pragma once

#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include <string_view>

namespace Shalltear::ScriptFlows {

	str NewComponentTitle(std::string_view language);

	void OpenCreateModulePopup(UI::Context& context);

	void OpenCreateComponentPopup(UI::Context& context);

	void OpenToolchainPopup(UI::Context& context);

} // namespace Shalltear::ScriptFlows
