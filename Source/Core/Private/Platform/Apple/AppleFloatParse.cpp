#include "Shalltear/Core/ParseFloat.h"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <xlocale.h>

namespace Shalltear {

	namespace {

		locale_t ClassicLocale() {
			static const locale_t locale = ::newlocale(LC_ALL_MASK, "C", nullptr);
			return locale;
		}

		bool IsDigit(char c) {
			return c >= '0' && c <= '9';
		}

		bool MatchCaseInsensitive(const char* p, const char* end, const char* literal) {
			while (*literal) {
				if (p == end || std::tolower(static_cast<unsigned char>(*p)) != *literal) {
					return false;
				}
				++p;
				++literal;
			}
			return true;
		}

		// maximal prefix matching std::from_chars general decimal/inf/nan grammar
		const char* ScanFloatToken(const char* begin, const char* end) {
			const char* p = begin;
			if (p == end) {
				return begin;
			}
			if (*p == '-') {
				++p;
				if (p == end) {
					return begin;
				}
			}

			if (MatchCaseInsensitive(p, end, "infinity")) {
				return p + 8;
			}
			if (MatchCaseInsensitive(p, end, "inf")) {
				return p + 3;
			}
			if (MatchCaseInsensitive(p, end, "nan")) {
				p += 3;
				if (p < end && *p == '(') {
					const char* q = p + 1;
					while (q < end && (std::isalnum(static_cast<unsigned char>(*q)) || *q == '_')) {
						++q;
					}
					if (q < end && *q == ')') {
						p = q + 1;
					}
				}
				return p;
			}

			bool hasDigits = false;
			while (p < end && IsDigit(*p)) {
				hasDigits = true;
				++p;
			}
			if (p < end && *p == '.') {
				++p;
				while (p < end && IsDigit(*p)) {
					hasDigits = true;
					++p;
				}
			}
			if (!hasDigits) {
				return begin;
			}

			if (p < end && (*p == 'e' || *p == 'E')) {
				const char* expStart = p;
				++p;
				if (p < end && (*p == '+' || *p == '-')) {
					++p;
				}
				const char* digitsStart = p;
				while (p < end && IsDigit(*p)) {
					++p;
				}
				if (p == digitsStart) {
					p = expStart;
				}
			}
			return p;
		}

		template <typename Float, typename ParseFn>
		std::from_chars_result ParseImpl(const char* begin, const char* end, Float& out, ParseFn parseFn) {
			if (!begin || !end || begin >= end) {
				return {begin, std::errc::invalid_argument};
			}
			const char* tokenEnd = ScanFloatToken(begin, end);
			if (tokenEnd == begin) {
				return {begin, std::errc::invalid_argument};
			}

			const size_t length = static_cast<size_t>(tokenEnd - begin);
			char stack[128];
			str heap;
			const char* cstr = nullptr;
			if (length < sizeof(stack)) {
				std::memcpy(stack, begin, length);
				stack[length] = '\0';
				cstr = stack;
			} else {
				heap.assign(begin, length);
				cstr = heap.c_str();
			}

			errno = 0;
			char* parsedEnd = nullptr;
			const Float value = parseFn(cstr, &parsedEnd, ClassicLocale());
			if (parsedEnd == cstr) {
				return {begin, std::errc::invalid_argument};
			}
			if (errno == ERANGE && (value == Float(0) || std::isinf(value))) {
				return {tokenEnd, std::errc::result_out_of_range};
			}
			out = value;
			return {tokenEnd, std::errc{}};
		}

	} // anonymous namespace

	std::from_chars_result ParseFloat(const char* begin, const char* end, f32& out) {
		return ParseImpl(begin, end, out, &::strtof_l);
	}

	std::from_chars_result ParseDouble(const char* begin, const char* end, f64& out) {
		return ParseImpl(begin, end, out, &::strtod_l);
	}

} // namespace Shalltear
