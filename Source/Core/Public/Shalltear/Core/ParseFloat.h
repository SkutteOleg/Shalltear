#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Types.h"

#include <charconv>

namespace Shalltear {

	SHALLTEAR_CORE_API std::from_chars_result ParseFloat(const char* begin, const char* end, f32& out);
	SHALLTEAR_CORE_API std::from_chars_result ParseDouble(const char* begin, const char* end, f64& out);

} // namespace Shalltear
