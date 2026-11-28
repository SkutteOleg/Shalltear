#include "ZipWriter.h"

#include "Inflate.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 LOCAL_HEADER = 0x04034B50;
		constexpr u32 CENTRAL_HEADER = 0x02014B50;
		constexpr u32 END_OF_DIRECTORY = 0x06054B50;
		constexpr u64 LOCAL_SIZE = 30;
		constexpr u64 CENTRAL_SIZE = 46;
		constexpr u64 END_SIZE = 22;
		constexpr u16 STORED = 0;
		constexpr u16 DEFLATED = 8;
		constexpr u16 VERSION = 10;
		constexpr u32 UNIX_HOST = 3;
		constexpr u16 DOS_DATE = (1 << 9) | (1 << 5) | 1;
		constexpr u64 MAX_ENTRIES = 0xFFFF;
		constexpr size_t CHUNK = 1 << 20;

		const std::array<u32, 256>& CRCTable() {
			static const std::array<u32, 256> table = [] {
				std::array<u32, 256> values{};
				for (u32 index = 0; index < 256; ++index) {
					u32 value = index;
					for (u32 bit = 0; bit < 8; ++bit) {
						value = (value & 1) ? 0xEDB88320u ^ (value >> 1) : value >> 1;
					}
					values[index] = value;
				}
				return values;
			}();
			return table;
		}

		u16 AlignmentPadding(u64 headerOffset, size_t nameLength, u32 alignment) {
			if (alignment <= 1) {
				return 0;
			}
			const u64 dataStart = headerOffset + LOCAL_SIZE + nameLength;
			u64 padding = (alignment - dataStart % alignment) % alignment;
			if (padding == 0) {
				return 0;
			}
			// room for field id, size and alignment
			while (padding < 6) {
				padding += alignment;
			}
			return static_cast<u16>(padding);
		}

		void Put16(Vector<u8>& out, u32 value) {
			out.push_back(static_cast<u8>(value));
			out.push_back(static_cast<u8>(value >> 8));
		}

		void Put32(Vector<u8>& out, u32 value) {
			Put16(out, value & 0xFFFFu);
			Put16(out, value >> 16);
		}

		u16 Get16(const u8* at) {
			return static_cast<u16>(at[0] | (at[1] << 8));
		}

		u32 Get32(const u8* at) {
			return static_cast<u32>(Get16(at)) | (static_cast<u32>(Get16(at + 2)) << 16);
		}

		struct Placed {
			u64 headerOffset = 0;
			u64 size = 0;
			u32 crc = 0;
			u16 padding = 0;
		};

		void WriteLocalHeader(Vector<u8>& out, std::string_view name, const Placed& placed, u32 alignment) {
			Put32(out, LOCAL_HEADER);
			Put16(out, VERSION);
			Put16(out, 0);
			Put16(out, STORED);
			Put16(out, 0);
			Put16(out, DOS_DATE);
			Put32(out, placed.crc);
			Put32(out, static_cast<u32>(placed.size));
			Put32(out, static_cast<u32>(placed.size));
			Put16(out, static_cast<u32>(name.size()));
			Put16(out, placed.padding);
			out.insert(out.end(), name.begin(), name.end());
			if (placed.padding > 0) {
				Put16(out, ZipWriter::ALIGNMENT_FIELD);
				Put16(out, static_cast<u32>(placed.padding - 4));
				Put16(out, alignment);
				out.resize(out.size() + placed.padding - 6, 0);
			}
		}

		void WriteCentralHeader(Vector<u8>& out, std::string_view name, const Placed& placed, u32 unixMode) {
			Put32(out, CENTRAL_HEADER);
			Put16(out, unixMode != 0 ? (UNIX_HOST << 8) | VERSION : VERSION);
			Put16(out, VERSION);
			Put16(out, 0);
			Put16(out, STORED);
			Put16(out, 0);
			Put16(out, DOS_DATE);
			Put32(out, placed.crc);
			Put32(out, static_cast<u32>(placed.size));
			Put32(out, static_cast<u32>(placed.size));
			Put16(out, static_cast<u32>(name.size()));
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put32(out, unixMode << 16);
			Put32(out, static_cast<u32>(placed.headerOffset));
			out.insert(out.end(), name.begin(), name.end());
		}

		bool WriteAll(std::ofstream& stream, const Vector<u8>& bytes) {
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return static_cast<bool>(stream);
		}

	} // anonymous namespace

	u32 ZipWriter::CRC32(std::span<const u8> bytes, u32 crc) {
		const std::array<u32, 256>& table = CRCTable();
		crc = ~crc;
		for (u8 byte : bytes) {
			crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8);
		}
		return ~crc;
	}

	void ZipWriter::AddFile(std::string_view name, const str& sourceFile, u32 alignment, u32 unixMode) {
		Entry entry;
		entry.name = str(name);
		entry.sourceFile = sourceFile;
		entry.alignment = alignment;
		entry.unixMode = unixMode;
		_entries.push_back(std::move(entry));
	}

	void ZipWriter::AddBytes(std::string_view name, std::span<const u8> bytes, u32 alignment, u32 unixMode) {
		Entry entry;
		entry.name = str(name);
		entry.bytes.assign(bytes.begin(), bytes.end());
		entry.alignment = alignment;
		entry.unixMode = unixMode;
		_entries.push_back(std::move(entry));
	}

	u64 ZipWriter::MeasureArchive(std::span<const ZipSizedEntry> entries) {
		u64 offset = 0;
		u64 central = 0;
		for (const ZipSizedEntry& entry : entries) {
			offset += LOCAL_SIZE + entry.name.size() + AlignmentPadding(offset, entry.name.size(), entry.alignment) + entry.size;
			central += CENTRAL_SIZE + entry.name.size();
		}
		return offset + central + END_SIZE;
	}

	bool ZipWriter::Finish(const str& outputPath, str& error) {
		Vector<u64> sizes{GetMemoryResource(MemTag::Editor)};
		Vector<ZipSizedEntry> sized{GetMemoryResource(MemTag::Editor)};
		for (const Entry& entry : _entries) {
			if (entry.name.empty() || entry.name.size() >= 0xFFFF || entry.name.front() == '/' || entry.name.find('\\') != str::npos) {
				error = std::format("'{}' isn't a valid entry name", entry.name);
				return false;
			}
			u64 size = entry.bytes.size();
			if (!entry.sourceFile.empty()) {
				std::error_code ec;
				size = static_cast<u64>(fs::file_size(fs::path{entry.sourceFile}, ec));
				if (ec) {
					error = std::format("couldn't read '{}' ({})", entry.sourceFile, ec.message());
					return false;
				}
			}
			sizes.push_back(size);
			sized.push_back(ZipSizedEntry{entry.name, size, entry.alignment});
		}
		if (_entries.size() > MAX_ENTRIES) {
			error = std::format("too many files for a zip without zip64 ({} of {})", _entries.size(), MAX_ENTRIES);
			return false;
		}
		const u64 total = MeasureArchive(sized);
		if (total > SIZE_LIMIT) {
			error = std::format("'{}' would be {} B (4 GB limit without zip64)", outputPath, total);
			return false;
		}

		std::error_code ec;
		fs::create_directories(fs::path{outputPath}.parent_path(), ec);
		std::ofstream stream(fs::path{outputPath}, std::ios::binary | std::ios::trunc);
		if (!stream) {
			error = std::format("couldn't write '{}'", outputPath);
			return false;
		}

		Vector<Placed> placed{GetMemoryResource(MemTag::Editor)};
		Vector<u8> header{GetMemoryResource(MemTag::Editor)};
		Vector<u8> chunk{GetMemoryResource(MemTag::Editor)};
		u64 offset = 0;
		for (size_t index = 0; index < _entries.size(); ++index) {
			const Entry& entry = _entries[index];
			Placed at;
			at.headerOffset = offset;
			at.size = sizes[index];
			at.padding = AlignmentPadding(offset, entry.name.size(), entry.alignment);
			if (entry.sourceFile.empty()) {
				at.crc = CRC32(entry.bytes);
			}
			header.clear();
			WriteLocalHeader(header, entry.name, at, entry.alignment);
			if (!WriteAll(stream, header)) {
				error = std::format("couldn't write '{}'", outputPath);
				return false;
			}

			if (entry.sourceFile.empty()) {
				if (!WriteAll(stream, entry.bytes)) {
					error = std::format("couldn't write '{}'", outputPath);
					return false;
				}
			} else {
				std::ifstream source(fs::path{entry.sourceFile}, std::ios::binary);
				u64 copied = 0;
				u32 crc = 0;
				chunk.resize(CHUNK);
				while (source && copied < at.size) {
					source.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(std::min<u64>(CHUNK, at.size - copied)));
					const size_t read = static_cast<size_t>(source.gcount());
					if (read == 0) {
						break;
					}
					crc = CRC32({chunk.data(), read}, crc);
					stream.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(read));
					copied += read;
				}
				if (copied != at.size || !stream) {
					error = std::format("'{}' changed size while being written into '{}'", entry.sourceFile, outputPath);
					return false;
				}
				at.crc = crc;
				const std::streamoff end = stream.tellp();
				Vector<u8> crcBytes{GetMemoryResource(MemTag::Editor)};
				Put32(crcBytes, crc);
				stream.seekp(static_cast<std::streamoff>(at.headerOffset + 14));
				WriteAll(stream, crcBytes);
				stream.seekp(end);
			}
			offset += LOCAL_SIZE + entry.name.size() + at.padding + at.size;
			placed.push_back(at);
		}

		Vector<u8> directory{GetMemoryResource(MemTag::Editor)};
		for (size_t index = 0; index < _entries.size(); ++index) {
			WriteCentralHeader(directory, _entries[index].name, placed[index], _entries[index].unixMode);
		}
		const u32 count = static_cast<u32>(_entries.size());
		const u32 directorySize = static_cast<u32>(directory.size());
		Put32(directory, END_OF_DIRECTORY);
		Put16(directory, 0);
		Put16(directory, 0);
		Put16(directory, count);
		Put16(directory, count);
		Put32(directory, directorySize);
		Put32(directory, static_cast<u32>(offset));
		Put16(directory, 0);
		if (!WriteAll(stream, directory)) {
			error = std::format("couldn't write '{}'", outputPath);
			return false;
		}
		stream.close();
		if (!stream) {
			error = std::format("couldn't finish '{}'", outputPath);
			return false;
		}
		return true;
	}

	bool ReadZipDirectory(const str& path, Vector<ZipEntryInfo>& out, str& error) {
		out.clear();
		std::ifstream stream(fs::path{path}, std::ios::binary);
		if (!stream) {
			error = std::format("couldn't open '{}'", path);
			return false;
		}
		stream.seekg(0, std::ios::end);
		const u64 fileSize = static_cast<u64>(stream.tellg());
		const u64 window = std::min<u64>(fileSize, END_SIZE + 0xFFFF);
		Vector<u8> tail(static_cast<size_t>(window), GetMemoryResource(MemTag::Editor));
		stream.seekg(static_cast<std::streamoff>(fileSize - window));
		stream.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(window));
		if (!stream || window < END_SIZE) {
			error = std::format("'{}' is too short to be a zip", path);
			return false;
		}
		size_t end = str::npos;
		for (size_t at = static_cast<size_t>(window - END_SIZE) + 1; at-- > 0;) {
			if (Get32(tail.data() + at) == END_OF_DIRECTORY) {
				end = at;
				break;
			}
		}
		if (end == str::npos) {
			error = std::format("'{}' has no end of central directory", path);
			return false;
		}
		const u32 count = Get16(tail.data() + end + 10);
		const u32 directorySize = Get32(tail.data() + end + 12);
		const u32 directoryOffset = Get32(tail.data() + end + 16);
		if (static_cast<u64>(directoryOffset) + directorySize > fileSize) {
			error = std::format("'{}' has a central directory past its end", path);
			return false;
		}
		Vector<u8> directory(directorySize, GetMemoryResource(MemTag::Editor));
		stream.seekg(static_cast<std::streamoff>(directoryOffset));
		stream.read(reinterpret_cast<char*>(directory.data()), static_cast<std::streamsize>(directorySize));
		if (!stream) {
			error = std::format("couldn't read the central directory of '{}'", path);
			return false;
		}

		size_t at = 0;
		for (u32 index = 0; index < count; ++index) {
			if (at + CENTRAL_SIZE > directory.size() || Get32(directory.data() + at) != CENTRAL_HEADER) {
				error = std::format("'{}' has a broken central directory entry {}", path, index);
				return false;
			}
			const u8* entry = directory.data() + at;
			const u16 nameLength = Get16(entry + 28);
			const u16 extraLength = Get16(entry + 30);
			const u16 commentLength = Get16(entry + 32);
			if (at + CENTRAL_SIZE + nameLength > directory.size()) {
				error = std::format("'{}' has a broken central directory entry {}", path, index);
				return false;
			}
			ZipEntryInfo info;
			info.versionMadeBy = Get16(entry + 4);
			info.method = Get16(entry + 10);
			info.externalAttributes = Get32(entry + 38);
			info.crc = Get32(entry + 16);
			info.compressedSize = Get32(entry + 20);
			info.size = Get32(entry + 24);
			info.headerOffset = Get32(entry + 42);
			info.name.assign(reinterpret_cast<const char*>(entry + CENTRAL_SIZE), nameLength);

			u8 local[LOCAL_SIZE];
			stream.seekg(static_cast<std::streamoff>(info.headerOffset));
			stream.read(reinterpret_cast<char*>(local), LOCAL_SIZE);
			if (!stream || Get32(local) != LOCAL_HEADER) {
				error = std::format("'{}' has no local header for '{}'", path, info.name);
				return false;
			}
			info.dataOffset = info.headerOffset + LOCAL_SIZE + Get16(local + 26) + Get16(local + 28);
			out.push_back(std::move(info));
			at += CENTRAL_SIZE + nameLength + extraLength + commentLength;
		}
		return true;
	}

	bool ZipReader::Open(const str& path, str& error) {
		_path = path;
		_stream = std::ifstream(fs::path{path}, std::ios::binary);
		return ReadZipDirectory(path, _entries, error);
	}

	bool ZipReader::Read(const ZipEntryInfo& entry, Vector<u8>& out, str& error) {
		if (entry.method != STORED && entry.method != DEFLATED) {
			error = std::format("'{}' in '{}' uses compression method {} (stored or deflate needed)", entry.name, _path, entry.method);
			return false;
		}
		Vector<u8> packed{GetMemoryResource(MemTag::Editor)};
		Vector<u8>& source = entry.method == STORED ? out : packed;
		source.resize(static_cast<size_t>(entry.compressedSize));
		_stream.clear();
		_stream.seekg(static_cast<std::streamoff>(entry.dataOffset));
		_stream.read(reinterpret_cast<char*>(source.data()), static_cast<std::streamsize>(source.size()));
		if (!_stream) {
			error = std::format("couldn't read '{}' from '{}'", entry.name, _path);
			return false;
		}
		if (entry.method == DEFLATED) {
			out.resize(static_cast<size_t>(entry.size));
			str detail;
			if (!Inflate::Raw(packed, out, detail)) {
				error = std::format("'{}' in '{}' couldn't be inflated ({})", entry.name, _path, detail);
				return false;
			}
		}
		if (out.size() != entry.size || ZipWriter::CRC32(out) != entry.crc) {
			error = std::format("'{}' in '{}' failed its CRC check", entry.name, _path);
			return false;
		}
		return true;
	}

	u32 ZipReader::GetUnixMode(const ZipEntryInfo& entry) {
		return (entry.versionMadeBy >> 8) == UNIX_HOST ? entry.externalAttributes >> 16 : 0;
	}

} // namespace Shalltear
