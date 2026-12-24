#include "UI/OpenTypeTables.h"

namespace Shalltear::UI::OpenType {

	u8 Reader::U8(u64 offset) {
		if (!Fits(offset, 1)) {
			ok = false;
			return 0;
		}
		return bytes[offset];
	}

	u16 Reader::U16(u64 offset) {
		if (!Fits(offset, 2)) {
			ok = false;
			return 0;
		}
		return static_cast<u16>((bytes[offset] << 8) | bytes[offset + 1]);
	}

	u32 Reader::U32(u64 offset) {
		if (!Fits(offset, 4)) {
			ok = false;
			return 0;
		}
		return (static_cast<u32>(bytes[offset]) << 24) | (static_cast<u32>(bytes[offset + 1]) << 16) |
			   (static_cast<u32>(bytes[offset + 2]) << 8) | static_cast<u32>(bytes[offset + 3]);
	}

	std::span<const u8> Reader::Slice(u64 offset, u64 size) {
		if (!Fits(offset, size)) {
			ok = false;
			return {};
		}
		return bytes.subspan(static_cast<size_t>(offset), static_cast<size_t>(size));
	}

	std::span<const u8> Reader::From(u64 offset) {
		if (offset > bytes.size()) {
			ok = false;
			return {};
		}
		return bytes.subspan(static_cast<size_t>(offset));
	}

	std::span<const u8> FindTable(std::span<const u8> font, u32 faceIndex, u32 tag) {
		Reader file{font};
		u64 directory = 0;
		if (file.U32(0) == Tag('t', 't', 'c', 'f')) {
			if (faceIndex >= file.U32(8)) {
				return {};
			}
			directory = file.U32(12 + static_cast<u64>(faceIndex) * 4);
		} else if (faceIndex != 0) {
			return {};
		}
		const u16 count = file.U16(directory + 4);
		for (u32 i = 0; i < count && file.ok; ++i) {
			const u64 record = directory + 12 + static_cast<u64>(i) * 16;
			if (file.U32(record) == tag) {
				const std::span<const u8> table = file.Slice(file.U32(record + 8), file.U32(record + 12));
				return file.ok ? table : std::span<const u8>{};
			}
		}
		return {};
	}

	i32 CoverageIndex(std::span<const u8> coverage, u32 glyph) {
		Reader table{coverage};
		const u16 format = table.U16(0);
		const u16 count = table.U16(2);
		if (!table.ok || glyph > 0xFFFF) {
			return -1;
		}
		i32 low = 0;
		i32 high = static_cast<i32>(count) - 1;
		if (format == 1) {
			if (!table.Fits(4, static_cast<u64>(count) * 2)) {
				return -1;
			}
			while (low <= high) {
				const i32 middle = (low + high) / 2;
				const u16 value = table.U16(4 + static_cast<u64>(middle) * 2);
				if (value == glyph) {
					return middle;
				}
				if (value < glyph) {
					low = middle + 1;
				} else {
					high = middle - 1;
				}
			}
			return -1;
		}
		if (format == 2) {
			if (!table.Fits(4, static_cast<u64>(count) * 6)) {
				return -1;
			}
			while (low <= high) {
				const i32 middle = (low + high) / 2;
				const u64 record = 4 + static_cast<u64>(middle) * 6;
				const u16 start = table.U16(record);
				const u16 end = table.U16(record + 2);
				if (glyph < start) {
					high = middle - 1;
				} else if (glyph > end) {
					low = middle + 1;
				} else {
					return static_cast<i32>(table.U16(record + 4)) + static_cast<i32>(glyph - start);
				}
			}
		}
		return -1;
	}

	u16 ClassOf(std::span<const u8> classDef, u32 glyph) {
		Reader table{classDef};
		const u16 format = table.U16(0);
		if (!table.ok || glyph > 0xFFFF) {
			return 0;
		}
		if (format == 1) {
			const u16 start = table.U16(2);
			const u16 count = table.U16(4);
			if (glyph < start || glyph - start >= count) {
				return 0;
			}
			return table.U16(6 + static_cast<u64>(glyph - start) * 2);
		}
		if (format == 2) {
			const u16 count = table.U16(2);
			if (!table.Fits(4, static_cast<u64>(count) * 6)) {
				return 0;
			}
			i32 low = 0;
			i32 high = static_cast<i32>(count) - 1;
			while (low <= high) {
				const i32 middle = (low + high) / 2;
				const u64 record = 4 + static_cast<u64>(middle) * 6;
				const u16 start = table.U16(record);
				const u16 end = table.U16(record + 2);
				if (glyph < start) {
					high = middle - 1;
				} else if (glyph > end) {
					low = middle + 1;
				} else {
					return table.U16(record + 4);
				}
			}
		}
		return 0;
	}

} // namespace Shalltear::UI::OpenType
