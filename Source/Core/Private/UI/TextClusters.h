#pragma once

#include "Shalltear/Core/EnumFlags.h"
#include "Shalltear/Core/Types.h"
#include "UI/EmojiData.generated.h"

#include <array>
#include <string_view>

namespace Shalltear::UI {

	// must match PROPERTIES in Scripts/make_emoji_data.py
	enum class EmojiProperty : u8 {
		None = 0,
		ExtendedPictographic = 1 << 0,
		EmojiPresentation = 1 << 1,
		DefaultIgnorable = 1 << 2,
	};
	SLT_ENUM_CLASS_FLAGS(EmojiProperty)

	enum class Presentation : u8 {
		Text,
		Emoji
	};

	EmojiProperty EmojiPropertiesOf(u32 codepoint);

	inline bool IsDefaultIgnorable(u32 codepoint) {
		return HasFlag(EmojiPropertiesOf(codepoint), EmojiProperty::DefaultIgnorable);
	}

	inline bool IsRegionalIndicator(u32 codepoint) {
		return codepoint >= 0x1F1E6 && codepoint <= 0x1F1FF;
	}

	inline bool IsVariationSelector(u32 codepoint) {
		return (codepoint >= 0xFE00 && codepoint <= 0xFE0F) || (codepoint >= 0xE0100 && codepoint <= 0xE01EF);
	}

	inline constexpr u32 INVALID_CODEPOINT = 0xFFFFFFFFu;
	inline constexpr u32 TEXT_SELECTOR = 0xFE0E;
	inline constexpr u32 EMOJI_SELECTOR = 0xFE0F;

	// at must be < limit
	u32 DecodeCodepoint(std::string_view utf8, u32 at, u32 limit, u32& next);

	struct TextCluster {
		u32 end = 0;
		u32 codepoints = 1;
		Presentation presentation = Presentation::Text;
		bool complex = false;
	};

	// never past limit
	TextCluster ScanCluster(std::string_view utf8, u32 begin, u32 limit);

	constexpr std::array<u64, 16> StarterBlockMask() {
		std::array<u64, 16> mask{};
		for (const EmojiData::Range& range : EmojiData::Ranges) {
			if (range.first >= 0x10000) {
				break;
			}
			if ((range.properties & 3u) == 0) {
				continue;
			}
			const u32 last = range.last < 0x10000 ? static_cast<u32>(range.last) : 0xFFFFu;
			for (u32 block = range.first >> 6; block <= last >> 6; ++block) {
				mask[block >> 6] |= 1ull << (block & 63);
			}
		}
		return mask;
	}

	inline constexpr std::array<u64, 16> StarterBlocks = StarterBlockMask();

	// next = byte after codepoint
	inline bool MayStartCluster(std::string_view utf8, u32 codepoint, u32 next, u32 limit) {
		const u8 lead = next < limit ? static_cast<u8>(utf8[next]) : u8{0};
		const bool extenderLead = lead == 0xE2 || lead == 0xEF || lead == 0xF0 || lead == 0xF3;
		return extenderLead || codepoint >= 0x10000 || ((StarterBlocks[codepoint >> 12] >> ((codepoint >> 6) & 63)) & 1u) != 0;
	}

} // namespace Shalltear::UI
