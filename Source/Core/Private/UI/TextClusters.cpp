#include "UI/TextClusters.h"

#include "UI/EmojiData.generated.h"

#include <algorithm>
#include <array>
#include <iterator>

namespace Shalltear::UI {

	namespace {

		constexpr u32 ZWJ = 0x200D;
		constexpr u32 KEYCAP = 0x20E3;
		constexpr u32 MIN_PROPERTY_CODEPOINT = EmojiData::Ranges[0].first;

		using BlockMask = std::array<u64, 4>;

		constexpr BlockMask BmpBlockMask() {
			BlockMask mask{};
			for (const EmojiData::Range& range : EmojiData::Ranges) {
				if (range.first >= 0x10000) {
					break;
				}
				const u32 last = std::min<u32>(range.last, 0xFFFF);
				for (u32 block = range.first >> 8; block <= last >> 8; ++block) {
					mask[block >> 6] |= 1ull << (block & 63);
				}
			}
			return mask;
		}

		constexpr BlockMask BmpBlocks = BmpBlockMask();

		bool IsControl(u32 codepoint) {
			return codepoint < 0x20 || (codepoint >= 0x7F && codepoint < 0xA0);
		}

		bool IsModifier(u32 codepoint) {
			return codepoint >= 0x1F3FB && codepoint <= 0x1F3FF;
		}

		bool IsTag(u32 codepoint) {
			return codepoint >= 0xE0020 && codepoint <= 0xE007F;
		}

		bool IsPictographic(u32 codepoint) {
			return HasFlag(EmojiPropertiesOf(codepoint), EmojiProperty::ExtendedPictographic);
		}

		bool IsKeycapBase(u32 codepoint) {
			return codepoint == '#' || codepoint == '*' || (codepoint >= '0' && codepoint <= '9');
		}

	} // anonymous namespace

	u32 DecodeCodepoint(std::string_view utf8, u32 at, u32 limit, u32& next) {
		const u8 lead = static_cast<u8>(utf8[at]);
		u32 extra = 0;
		u32 codepoint = 0;
		if (lead < 0x80) {
			next = at + 1;
			return lead;
		}
		if ((lead >> 5) == 0x6) {
			codepoint = lead & 0x1F;
			extra = 1;
		} else if ((lead >> 4) == 0xE) {
			codepoint = lead & 0x0F;
			extra = 2;
		} else if ((lead >> 3) == 0x1E) {
			codepoint = lead & 0x07;
			extra = 3;
		} else {
			next = at + 1;
			return INVALID_CODEPOINT;
		}
		if (at + extra >= limit) {
			next = limit;
			return INVALID_CODEPOINT;
		}
		for (u32 k = 1; k <= extra; ++k) {
			const u8 trail = static_cast<u8>(utf8[at + k]);
			if ((trail & 0xC0) != 0x80) {
				next = at + k;
				return INVALID_CODEPOINT;
			}
			codepoint = (codepoint << 6) | (trail & 0x3F);
		}
		next = at + extra + 1;
		return codepoint;
	}

	EmojiProperty EmojiPropertiesOf(u32 codepoint) {
		if (codepoint < MIN_PROPERTY_CODEPOINT || (codepoint < 0x10000 && ((BmpBlocks[codepoint >> 14] >> ((codepoint >> 8) & 63)) & 1u) == 0)) {
			return EmojiProperty::None;
		}
		const auto after = std::upper_bound(std::begin(EmojiData::Ranges), std::end(EmojiData::Ranges), codepoint,
											[](u32 value, const EmojiData::Range& range) { return value < range.first; });
		if (after == std::begin(EmojiData::Ranges)) {
			return EmojiProperty::None;
		}
		const EmojiData::Range& range = *std::prev(after);
		return codepoint <= range.last ? static_cast<EmojiProperty>(range.properties) : EmojiProperty::None;
	}

	TextCluster ScanCluster(std::string_view utf8, u32 begin, u32 limit) {
		TextCluster cluster;
		u32 cursor = begin;
		const u32 base = DecodeCodepoint(utf8, begin, limit, cursor);
		cluster.end = cursor;
		if (base == INVALID_CODEPOINT || IsControl(base)) {
			return cluster;
		}
		const EmojiProperty properties = EmojiPropertiesOf(base);
		const bool pictographic = HasFlag(properties, EmojiProperty::ExtendedPictographic);
		const bool presented = HasFlag(properties, EmojiProperty::EmojiPresentation);
		const bool emojiBase = pictographic || presented || IsRegionalIndicator(base) || IsKeycapBase(base);
		bool joined = false;
		u32 selector = 0;
		if (IsRegionalIndicator(base) && cursor < limit) {
			u32 after = 0;
			if (IsRegionalIndicator(DecodeCodepoint(utf8, cursor, limit, after))) {
				cursor = after;
				++cluster.codepoints;
				joined = true;
			}
		}
		while (cursor < limit) {
			u32 after = 0;
			const u32 codepoint = DecodeCodepoint(utf8, cursor, limit, after);
			if (IsVariationSelector(codepoint)) {
				if (selector == 0 && (codepoint == TEXT_SELECTOR || codepoint == EMOJI_SELECTOR)) {
					selector = codepoint;
				}
			} else if (IsModifier(codepoint) || IsTag(codepoint) || codepoint == KEYCAP) {
				joined = true;
			} else if (codepoint == ZWJ) {
				u32 afterJoined = after;
				const u32 joinedTo = after < limit ? DecodeCodepoint(utf8, after, limit, afterJoined) : INVALID_CODEPOINT;
				if (pictographic && joinedTo != INVALID_CODEPOINT && IsPictographic(joinedTo)) {
					cursor = afterJoined;
					cluster.codepoints += 2;
					joined = true;
					continue;
				}
			} else {
				break;
			}
			cursor = after;
			++cluster.codepoints;
		}
		cluster.end = cursor;
		cluster.complex = cluster.codepoints > 1 || pictographic || presented || IsRegionalIndicator(base);
		if (selector == TEXT_SELECTOR || !emojiBase) {
			cluster.presentation = Presentation::Text;
		} else if (selector == EMOJI_SELECTOR || joined || presented) {
			cluster.presentation = Presentation::Emoji;
		}
		return cluster;
	}

} // namespace Shalltear::UI
