#pragma once

#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/UI/UISystem.h"

namespace Shalltear::UIScreenInternal {

	UIScreenDesc::Target GetTarget();
	Vec2I GetSize();
	bool ScreenWantsKeyboard();

} // namespace Shalltear::UIScreenInternal
