#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <fstream>
#include <span>
#include <string_view>

namespace Shalltear {

	struct ZipSizedEntry {
		std::string_view name;
		u64 size = 0;
		u32 alignment = 1;
	};

	struct ZipEntryInfo {
		str name;
		u16 method = 0;
		u16 versionMadeBy = 0;
		u32 crc = 0;
		u32 externalAttributes = 0;
		u64 size = 0;
		u64 compressedSize = 0;
		u64 headerOffset = 0;
		u64 dataOffset = 0;
	};

	class SHALLTEAR_EDITOR_API ZipWriter {
	public:
		static constexpr u64 SIZE_LIMIT = 0xFFFFFFFFull;
		static constexpr u16 ALIGNMENT_FIELD = 0xD935;

		void AddFile(std::string_view name, const str& sourceFile, u32 alignment, u32 unixMode = 0);
		void AddBytes(std::string_view name, std::span<const u8> bytes, u32 alignment, u32 unixMode = 0);

		u32 GetEntryCount() const { return static_cast<u32>(_entries.size()); }

		// stored entries, each data start padded to its alignment
		bool Finish(const str& outputPath, str& error);

		static u64 MeasureArchive(std::span<const ZipSizedEntry> entries);
		static u32 CRC32(std::span<const u8> bytes, u32 crc = 0);
	private:
		struct Entry {
			str name;
			str sourceFile;
			Vector<u8> bytes;
			u32 alignment = 1;
			u32 unixMode = 0;
		};

		Vector<Entry> _entries;
	};

	SHALLTEAR_EDITOR_API bool ReadZipDirectory(const str& path, Vector<ZipEntryInfo>& out, str& error);

	class SHALLTEAR_EDITOR_API ZipReader {
	public:
		bool Open(const str& path, str& error);

		const Vector<ZipEntryInfo>& GetEntries() const { return _entries; }

		// stored or deflated, CRC checked
		bool Read(const ZipEntryInfo& entry, Vector<u8>& out, str& error);

		static u32 GetUnixMode(const ZipEntryInfo& entry);
	private:
		str _path;
		Vector<ZipEntryInfo> _entries;
		std::ifstream _stream;
	};

} // namespace Shalltear
