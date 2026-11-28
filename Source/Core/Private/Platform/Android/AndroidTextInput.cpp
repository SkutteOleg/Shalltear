#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidInput.h"
#include "Platform/TextInputBackend.h"

#include <algorithm>

namespace Shalltear::Android {

	namespace {

		size_t SequenceLength(u8 lead) {
			if (lead >= 0xF0) {
				return 4;
			}
			if (lead >= 0xE0) {
				return 3;
			}
			return lead >= 0xC0 ? 2 : 1;
		}

		size_t DecodeUTF8(std::string_view text, size_t at, char32_t& out) {
			const u8 lead = static_cast<u8>(text[at]);
			const size_t length = SequenceLength(lead);
			if (at + length > text.size()) {
				out = 0xFFFD;
				return text.size() - at;
			}
			out = length == 1 ? lead : static_cast<char32_t>(lead & (0x7F >> length));
			for (size_t next = 1; next < length; ++next) {
				out = (out << 6) | (static_cast<u8>(text[at + next]) & 0x3F);
			}
			return length;
		}

		void Begin(const TextInputDesc& desc, const TextInputState& state, u64 count) {
			if (const auto begin = GetBridge().GetHooks().textBegin) {
				begin(static_cast<i32>(desc.kind), desc.multiline, state.text, UTF16Before(state.text, state.selectionStart),
					  UTF16Before(state.text, state.selectionEnd), count);
			}
		}

		void SetState(const TextInputState& state, u64 count) {
			if (const auto setState = GetBridge().GetHooks().textSetState) {
				setState(state.text, UTF16Before(state.text, state.selectionStart), UTF16Before(state.text, state.selectionEnd), count);
			}
		}

		void End() {
			if (const auto end = GetBridge().GetHooks().textEnd) {
				end();
			}
		}

	} // anonymous namespace

	u32 CodePointsBeforeUTF16(std::u16string_view units, i32 offset) {
		const size_t end = std::min(units.size(), static_cast<size_t>(std::max(offset, 0)));
		u32 count = 0;
		for (size_t at = 0; at < end; ++at) {
			count += units[at] >= 0xDC00 && units[at] < 0xE000 && at > 0 && units[at - 1] >= 0xD800 && units[at - 1] < 0xDC00 ? 0 : 1;
		}
		return count;
	}

	i32 UTF16Before(std::string_view utf8, u32 codePoints) {
		i32 units = 0;
		u32 seen = 0;
		for (size_t at = 0; at < utf8.size() && seen < codePoints; ++seen) {
			char32_t codepoint = 0;
			at += DecodeUTF8(utf8, at, codepoint);
			units += codepoint >= 0x10000 ? 2 : 1;
		}
		return units;
	}

	std::u16string UTF8ToUTF16(std::string_view utf8) {
		std::u16string units;
		units.reserve(utf8.size());
		for (size_t at = 0; at < utf8.size();) {
			char32_t codepoint = 0;
			at += DecodeUTF8(utf8, at, codepoint);
			if (codepoint >= 0x10000) {
				codepoint -= 0x10000;
				units.push_back(static_cast<char16_t>(0xD800 + (codepoint >> 10)));
				units.push_back(static_cast<char16_t>(0xDC00 + (codepoint & 0x3FF)));
			} else {
				units.push_back(static_cast<char16_t>(codepoint));
			}
		}
		return units;
	}

	str UTF16ToUTF8(std::u16string_view units) {
		str utf8;
		utf8.reserve(units.size());
		for (size_t at = 0; at < units.size(); ++at) {
			char32_t codepoint = units[at];
			if (codepoint >= 0xD800 && codepoint < 0xDC00 && at + 1 < units.size() && units[at + 1] >= 0xDC00 && units[at + 1] < 0xE000) {
				codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (units[at + 1] - 0xDC00);
				++at;
			} else if (codepoint >= 0xD800 && codepoint < 0xE000) {
				codepoint = 0xFFFD;
			}
			if (codepoint < 0x80) {
				utf8 += static_cast<char>(codepoint);
			} else if (codepoint < 0x800) {
				utf8 += static_cast<char>(0xC0 | (codepoint >> 6));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			} else if (codepoint < 0x10000) {
				utf8 += static_cast<char>(0xE0 | (codepoint >> 12));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			} else {
				utf8 += static_cast<char>(0xF0 | (codepoint >> 18));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
				utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
				utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
			}
		}
		return utf8;
	}

} // namespace Shalltear::Android

namespace Shalltear::Platform {

	const TextInputBackend& GetTextInputBackend() {
		static const TextInputBackend backend{true, &Android::Begin, &Android::SetState, &Android::End};
		// a process with no app has no input method (text from keys)
		static const TextInputBackend keys{};
		return Android::GetVM() ? backend : keys;
	}

} // namespace Shalltear::Platform
