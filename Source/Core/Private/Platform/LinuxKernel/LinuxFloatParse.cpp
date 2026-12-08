#include "Shalltear/Core/ParseFloat.h"

namespace Shalltear {

	std::from_chars_result ParseFloat(const char* begin, const char* end, f32& out) {
		f32 parsed = 0.0f;
		const std::from_chars_result result = std::from_chars(begin, end, parsed);
		if (result.ec == std::errc{}) {
			out = parsed;
		}
		return result;
	}

	std::from_chars_result ParseDouble(const char* begin, const char* end, f64& out) {
		f64 parsed = 0.0;
		const std::from_chars_result result = std::from_chars(begin, end, parsed);
		if (result.ec == std::errc{}) {
			out = parsed;
		}
		return result;
	}

} // namespace Shalltear
