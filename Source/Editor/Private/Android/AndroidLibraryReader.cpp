#include "Android/AndroidLibraryReader.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace Shalltear::AndroidLibraryReader {

	namespace {

		constexpr u32 PT_LOAD = 1;
		constexpr u32 PT_DYNAMIC = 2;
		constexpr u32 PT_GNU_RELRO = 0x6474E552;
		constexpr i64 DT_NULL = 0;
		constexpr i64 DT_NEEDED = 1;
		constexpr i64 DT_STRTAB = 5;
		constexpr i64 DT_STRSZ = 10;
		constexpr i64 DT_SONAME = 14;
		constexpr size_t HEADER_SIZE = 64;
		constexpr size_t SEGMENT_SIZE = 56;
		constexpr size_t DYNAMIC_SIZE = 16;

		constexpr std::string_view SystemLibraries[] = {
			"libaaudio.so",
			"libamidi.so",
			"libandroid.so",
			"libbinder_ndk.so",
			"libc.so",
			"libcamera2ndk.so",
			"libdl.so",
			"libEGL.so",
			"libGLESv1_CM.so",
			"libGLESv2.so",
			"libGLESv3.so",
			"libicu.so",
			"libjnigraphics.so",
			"liblog.so",
			"libm.so",
			"libmediandk.so",
			"libnativewindow.so",
			"libneuralnetworks.so",
			"libOpenMAXAL.so",
			"libOpenSLES.so",
			"libstdc++.so",
			"libsync.so",
			"libvulkan.so",
			"libz.so",
		};

		template <typename T>
		bool ReadAt(std::span<const u8> bytes, u64 offset, T& out) {
			if (offset > bytes.size() || bytes.size() - offset < sizeof(T)) {
				return false;
			}
			std::memcpy(&out, bytes.data() + offset, sizeof(T));
			return true;
		}

		bool AddressToOffset(const Library& library, u64 address, u64& offset) {
			for (const Segment& segment : library.segments) {
				if (segment.type == PT_LOAD && address >= segment.address && address < segment.address + segment.fileSize) {
					offset = address - segment.address + segment.offset;
					return true;
				}
			}
			return false;
		}

		str TextAt(std::span<const u8> bytes, u64 table, u64 tableSize, u64 at) {
			if (at >= tableSize || table + at >= bytes.size()) {
				return {};
			}
			const u64 limit = std::min<u64>(bytes.size(), table + tableSize);
			u64 end = table + at;
			while (end < limit && bytes[end] != 0) {
				++end;
			}
			return str(reinterpret_cast<const char*>(bytes.data() + table + at), static_cast<size_t>(end - table - at));
		}

	} // anonymous namespace

	bool Read(std::span<const u8> bytes, Library& out, str& error) {
		out = Library{};
		if (bytes.size() < HEADER_SIZE || std::memcmp(bytes.data(), "\x7F"
																	"ELF",
													  4) != 0) {
			error = "not an ELF file";
			return false;
		}
		if (bytes[4] != 2 || bytes[5] != 1) {
			error = "not a 64 bit little endian ELF file";
			return false;
		}
		u64 segmentOffset = 0;
		u16 segmentSize = 0;
		u16 segmentCount = 0;
		if (!ReadAt(bytes, 0x12, out.machine) || !ReadAt(bytes, 0x20, segmentOffset) || !ReadAt(bytes, 0x36, segmentSize) ||
			!ReadAt(bytes, 0x38, segmentCount) || segmentSize < SEGMENT_SIZE) {
			error = "broken ELF header";
			return false;
		}
		for (u16 index = 0; index < segmentCount; ++index) {
			const u64 at = segmentOffset + u64{index} * segmentSize;
			Segment segment;
			if (!ReadAt(bytes, at, segment.type) || !ReadAt(bytes, at + 4, segment.flags) || !ReadAt(bytes, at + 8, segment.offset) ||
				!ReadAt(bytes, at + 16, segment.address) || !ReadAt(bytes, at + 32, segment.fileSize) || !ReadAt(bytes, at + 40, segment.memorySize) ||
				!ReadAt(bytes, at + 48, segment.alignment)) {
				error = std::format("program header {} is past the end of the file", index);
				return false;
			}
			out.segments.push_back(segment);
		}

		const Segment* dynamic = nullptr;
		for (const Segment& segment : out.segments) {
			if (segment.type == PT_DYNAMIC) {
				dynamic = &segment;
			}
		}
		if (!dynamic) {
			return true;
		}
		u64 table = 0;
		u64 tableSize = 0;
		Vector<u64> needed{GetMemoryResource(MemTag::Editor)};
		u64 soname = 0;
		bool hasSoname = false;
		for (u64 at = 0; at + DYNAMIC_SIZE <= dynamic->fileSize; at += DYNAMIC_SIZE) {
			i64 tag = 0;
			u64 value = 0;
			if (!ReadAt(bytes, dynamic->offset + at, tag) || !ReadAt(bytes, dynamic->offset + at + 8, value)) {
				error = "dynamic section is past the end of the file";
				return false;
			}
			if (tag == DT_NULL) {
				break;
			}
			if (tag == DT_NEEDED) {
				needed.push_back(value);
			} else if (tag == DT_STRTAB) {
				table = value;
			} else if (tag == DT_STRSZ) {
				tableSize = value;
			} else if (tag == DT_SONAME) {
				soname = value;
				hasSoname = true;
			}
		}
		u64 tableOffset = 0;
		if ((!needed.empty() || hasSoname) && !AddressToOffset(out, table, tableOffset)) {
			error = "dynamic string table is outside loaded segments";
			return false;
		}
		for (u64 name : needed) {
			out.needed.push_back(TextAt(bytes, tableOffset, tableSize, name));
		}
		if (hasSoname) {
			out.soname = TextAt(bytes, tableOffset, tableSize, soname);
		}
		return true;
	}

	bool IsSystemLibrary(std::string_view name) {
		return std::find(std::begin(SystemLibraries), std::end(SystemLibraries), name) != std::end(SystemLibraries);
	}

	void Check(std::string_view name, const Library& library, Vector<str>& problems) {
		const Segment* relro = nullptr;
		for (const Segment& segment : library.segments) {
			if (segment.type == PT_LOAD && segment.alignment < PAGE_ALIGNMENT) {
				problems.push_back(std::format("'{}' has a segment aligned to {} ({} needed). Rebuild it with -Wl,-z,max-page-size={}.", name,
											   segment.alignment, PAGE_ALIGNMENT, PAGE_ALIGNMENT));
			}
			if (segment.type == PT_GNU_RELRO) {
				relro = &segment;
			}
		}
		if (relro) {
			const u64 end = relro->address + relro->memorySize;
			for (const Segment& segment : library.segments) {
				const u64 segmentEnd = segment.address + segment.memorySize;
				// a protected page past this end would cover writable data
				if (segment.type == PT_LOAD && relro->address >= segment.address && relro->address < segmentEnd && end < segmentEnd &&
					end % PAGE_ALIGNMENT != 0) {
					problems.push_back(std::format("'{}' ends read only relocations at {:#x} inside a writable segment ({} alignment needed). "
												   "Rebuild it with lld + -Wl,-z,max-page-size={}.",
												   name, end, PAGE_ALIGNMENT, PAGE_ALIGNMENT));
				}
			}
		}
		for (const str& needed : library.needed) {
			if (!IsSystemLibrary(needed)) {
				problems.push_back(std::format("'{}' needs '{}' (not an Android system library).", name, needed));
			}
		}
	}

} // namespace Shalltear::AndroidLibraryReader
