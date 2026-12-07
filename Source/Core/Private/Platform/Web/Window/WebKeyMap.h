#pragma once

#include "Shalltear/Core/Input/InputCodes.h"

#include <string_view>

namespace Shalltear::Web {

	// code: KeyboardEvent.code, produced: KeyboardEvent.key when it is 1 code point, else 0
	Key KeyFromEvent(std::string_view code, char32_t produced);

	// evdev's code (Linux's scancode), 0 for an unknown code
	u16 ScancodeFromCode(std::string_view code);

	// empty for a key without a code
	std::string_view CodeOfKey(Key key);

} // namespace Shalltear::Web
