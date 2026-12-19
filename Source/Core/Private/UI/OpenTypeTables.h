#pragma once

#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::UI::OpenType {

	constexpr u32 Tag(char a, char b, char c, char d) {
		return (static_cast<u32>(static_cast<u8>(a)) << 24) | (static_cast<u32>(static_cast<u8>(b)) << 16) |
			   (static_cast<u32>(static_cast<u8>(c)) << 8) | static_cast<u32>(static_cast<u8>(d));
	}

	// big endian, read past end -> 0 + ok cleared
	struct Reader {
		std::span<const u8> bytes;
		bool ok = true;

		bool Fits(u64 offset, u64 size) const { return offset <= bytes.size() && size <= bytes.size() - offset; }
		u8 U8(u64 offset);
		u16 U16(u64 offset);
		i16 I16(u64 offset) { return static_cast<i16>(U16(offset)); }
		u32 U32(u64 offset);
		// [offset, offset + size), empty + !ok when out of range
		std::span<const u8> Slice(u64 offset, u64 size);
		// [offset, end)
		std::span<const u8> From(u64 offset);
	};

	std::span<const u8> FindTable(std::span<const u8> font, u32 faceIndex, u32 tag);

	i32 CoverageIndex(std::span<const u8> coverage, u32 glyph);

	u16 ClassOf(std::span<const u8> classDef, u32 glyph);

} // namespace Shalltear::UI::OpenType
