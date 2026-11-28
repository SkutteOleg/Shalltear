#include "TestsPCH.h"

#include "Android/AndroidSteps.h"
#include "ZipWriter.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	struct CentralEntry {
		str name;
		u16 method = 0;
		u32 crc = 0;
		u32 size = 0;
		u32 offset = 0;
	};

	u16 Get16(const str& bytes, size_t at) {
		return static_cast<u16>(static_cast<u8>(bytes[at]) | (static_cast<u8>(bytes[at + 1]) << 8));
	}

	u32 Get32(const str& bytes, size_t at) {
		return static_cast<u32>(Get16(bytes, at)) | (static_cast<u32>(Get16(bytes, at + 2)) << 16);
	}

	Vector<CentralEntry> ReadCentral(const str& bytes) {
		Vector<CentralEntry> out{GetMemoryResource(MemTag::Debug)};
		const size_t end = bytes.size() - 22;
		EXPECT_EQ(Get32(bytes, end), 0x06054B50u);
		const u32 count = Get16(bytes, end + 10);
		const u32 directorySize = Get32(bytes, end + 12);
		size_t at = Get32(bytes, end + 16);
		EXPECT_EQ(at + directorySize, end);
		for (u32 index = 0; index < count; ++index) {
			EXPECT_EQ(Get32(bytes, at), 0x02014B50u);
			CentralEntry entry;
			entry.method = Get16(bytes, at + 10);
			entry.crc = Get32(bytes, at + 16);
			entry.size = Get32(bytes, at + 24);
			const u16 nameLength = Get16(bytes, at + 28);
			const u16 extraLength = Get16(bytes, at + 30);
			const u16 commentLength = Get16(bytes, at + 32);
			entry.offset = Get32(bytes, at + 42);
			entry.name = bytes.substr(at + 46, nameLength);
			out.push_back(entry);
			at += 46 + nameLength + extraLength + commentLength;
		}
		return out;
	}

	size_t DataOffset(const str& bytes, const CentralEntry& entry) {
		return entry.offset + 30 + Get16(bytes, entry.offset + 26) + Get16(bytes, entry.offset + 28);
	}

	class ZipWriterTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_zipwriter_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
		}

		void TearDown() override {
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		str File(const char* name, size_t size, char fill) const {
			const fs::path path = _root / name;
			std::ofstream(path, std::ios::binary) << str(size, fill);
			return path.generic_string();
		}

		str Out() const { return (_root / "out.zip").generic_string(); }

		str Read(const str& path) const {
			std::ifstream stream(fs::path(path), std::ios::binary);
			return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		}
	};

} // anonymous namespace

TEST_F(ZipWriterTest, EntriesAreStored) {
	const u8 hello[] = {'h', 'e', 'l', 'l', 'o'};
	ZipWriter writer;
	writer.AddBytes("assets/hello.txt", hello, 4);
	writer.AddFile("classes.dex", File("classes.dex", 1000, 'd'), 4);
	str error;
	ASSERT_TRUE(writer.Finish(Out(), error)) << error;

	EXPECT_EQ(ZipWriter::CRC32(hello), 0x3610A686u);
	const str bytes = Read(Out());
	const Vector<CentralEntry> central = ReadCentral(bytes);
	ASSERT_EQ(central.size(), 2u);
	EXPECT_EQ(central[0].name, "assets/hello.txt");
	EXPECT_EQ(central[0].crc, 0x3610A686u);
	EXPECT_EQ(central[1].crc, ZipWriter::CRC32({reinterpret_cast<const u8*>(str(1000, 'd').data()), 1000}));
	for (const CentralEntry& entry : central) {
		EXPECT_EQ(entry.method, 0) << entry.name;
		EXPECT_EQ(Get16(bytes, entry.offset + 8), 0) << entry.name;
		EXPECT_EQ(Get32(bytes, entry.offset + 18), entry.size) << entry.name;
		EXPECT_EQ(Get32(bytes, entry.offset + 22), entry.size) << entry.name;
	}
	EXPECT_EQ(bytes.substr(DataOffset(bytes, central[0]), 5), "hello");
	EXPECT_EQ(bytes.substr(DataOffset(bytes, central[1]), 1000), str(1000, 'd'));
}

TEST_F(ZipWriterTest, LibrariesStartOn16KBoundaries) {
	ZipWriter writer;
	writer.AddFile("AndroidManifest.xml", File("manifest", 101, 'm'), 4);
	writer.AddFile("lib/arm64-v8a/libShalltearPlayer.so", File("player", 5003, 'p'), 16384);
	writer.AddFile("lib/arm64-v8a/libVkLayer_khronos_validation.so", File("layer", 777, 'v'), 16384);
	str error;
	ASSERT_TRUE(writer.Finish(Out(), error)) << error;

	const str bytes = Read(Out());
	const Vector<CentralEntry> central = ReadCentral(bytes);
	ASSERT_EQ(central.size(), 3u);
	for (size_t index = 1; index < central.size(); ++index) {
		const CentralEntry& entry = central[index];
		EXPECT_EQ(DataOffset(bytes, entry) % 16384, 0u) << entry.name;
		const u16 extra = Get16(bytes, entry.offset + 28);
		ASSERT_GE(extra, 6) << entry.name;
		const size_t field = entry.offset + 30 + entry.name.size();
		EXPECT_EQ(Get16(bytes, field), 0xD935) << entry.name;
		EXPECT_EQ(Get16(bytes, field + 2), extra - 4) << entry.name;
		EXPECT_EQ(Get16(bytes, field + 4), 16384) << entry.name;
	}
	EXPECT_EQ(bytes.substr(DataOffset(bytes, central[1]), 5003), str(5003, 'p'));
}

TEST_F(ZipWriterTest, OthersStartOn4) {
	ZipWriter writer;
	Vector<ZipSizedEntry> sized{GetMemoryResource(MemTag::Debug)};
	const char* names[] = {"a", "bb", "ccc", "dddd", "eeeee", "ffffff", "res/g.png"};
	size_t size = 1;
	for (const char* name : names) {
		writer.AddFile(name, File(name[0] == 'r' ? "g" : name, size, 'x'), 4);
		sized.push_back(ZipSizedEntry{name, size, 4});
		size += 3;
	}
	str error;
	ASSERT_TRUE(writer.Finish(Out(), error)) << error;

	const str bytes = Read(Out());
	for (const CentralEntry& entry : ReadCentral(bytes)) {
		EXPECT_EQ(DataOffset(bytes, entry) % 4, 0u) << entry.name;
	}
	EXPECT_EQ(ZipWriter::MeasureArchive(sized), bytes.size());
}

TEST_F(ZipWriterTest, CentralDirectoryMatches) {
	ZipWriter writer;
	writer.AddFile("AndroidManifest.xml", File("manifest", 300, 'm'), 4);
	writer.AddFile("classes.dex", File("dex", 4097, 'd'), 4);
	writer.AddFile("lib/x86_64/libShalltearPlayer.so", File("player", 20000, 'p'), 16384);
	writer.AddFile("assets/Data/Content.slpak", File("pak", 12345, 'c'), 4);
	str error;
	ASSERT_TRUE(writer.Finish(Out(), error)) << error;

	const str bytes = Read(Out());
	const Vector<CentralEntry> central = ReadCentral(bytes);
	ASSERT_EQ(central.size(), 4u);
	Vector<ZipEntryInfo> listed{GetMemoryResource(MemTag::Debug)};
	ASSERT_TRUE(ReadZipDirectory(Out(), listed, error)) << error;
	ASSERT_EQ(listed.size(), central.size());
	for (size_t index = 0; index < central.size(); ++index) {
		const CentralEntry& entry = central[index];
		ASSERT_EQ(Get32(bytes, entry.offset), 0x04034B50u) << entry.name;
		const u16 nameLength = Get16(bytes, entry.offset + 26);
		EXPECT_EQ(bytes.substr(entry.offset + 30, nameLength), entry.name);
		EXPECT_EQ(Get32(bytes, entry.offset + 14), entry.crc) << entry.name;
		EXPECT_EQ(ZipWriter::CRC32({reinterpret_cast<const u8*>(bytes.data() + DataOffset(bytes, entry)), entry.size}), entry.crc) << entry.name;
		EXPECT_EQ(listed[index].name, entry.name);
		EXPECT_EQ(listed[index].dataOffset, DataOffset(bytes, entry)) << entry.name;
		EXPECT_EQ(listed[index].size, entry.size) << entry.name;
		EXPECT_EQ(listed[index].method, 0) << entry.name;
	}
}

TEST_F(ZipWriterTest, RefusesPastFourGigabytes) {
	const ZipSizedEntry small[] = {{"AndroidManifest.xml", 4000, 4}, {"lib/arm64-v8a/libShalltearPlayer.so", 60'000'000, 16384}};
	const ZipSizedEntry large[] = {{"AndroidManifest.xml", 4000, 4},
								   {"lib/arm64-v8a/libShalltearPlayer.so", 60'000'000, 16384},
								   {"assets/Data/Content.slpak", 4'250'000'000ull, 4}};
	str error;
	EXPECT_TRUE(AndroidSteps::CheckPackageSize(ZipWriter::MeasureArchive(small), error)) << error;
	EXPECT_GT(ZipWriter::MeasureArchive(large), ZipWriter::SIZE_LIMIT);
	EXPECT_FALSE(AndroidSteps::CheckPackageSize(ZipWriter::MeasureArchive(large), error));
	EXPECT_NE(error.find("over 4 GB"), str::npos) << error;
	EXPECT_NE(error.find("Split Content"), str::npos) << error;
	EXPECT_FALSE(fs::exists(Out()));
}
