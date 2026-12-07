#include "TestsPCH.h"

#include "Shalltear/Core/Asset/Asset.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/TextAsset.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Scene.h"

#include "Shalltear/Editor/CookOps.h"

#include <array>
#include <filesystem>
#include <thread>
#include <vector>

using namespace Shalltear;

extern "C" {
void ShalltearTestsAddContent(const char* path, const u8* bytes, i32 size);
void ShalltearTestsRemoveContent(const char* path);
}

namespace {

	constexpr const char* ENTRY = "WebContentTest/Entry.bin";
	constexpr u64 ENTRY_SIZE = 70001;

	u8 FixtureByte(u64 index) {
		return static_cast<u8>((static_cast<u32>(index) * 2654435761u) >> 24);
	}

	bool MatchesFixture(const FileReader& reader, u64 offset, size_t count) {
		std::vector<u8> bytes(count);
		if (!reader.ReadAt(offset, bytes)) {
			return false;
		}
		for (size_t at = 0; at < count; ++at) {
			if (bytes[at] != FixtureByte(offset + at)) {
				return false;
			}
		}
		return true;
	}

	class WebContentTest : public ::testing::Test {
	protected:
		void SetUp() override {
			std::vector<u8> bytes(ENTRY_SIZE);
			for (u64 at = 0; at < ENTRY_SIZE; ++at) {
				bytes[at] = FixtureByte(at);
			}
			ShalltearTestsAddContent(ENTRY, bytes.data(), static_cast<i32>(bytes.size()));
		}

		void TearDown() override { ShalltearTestsRemoveContent(ENTRY); }
	};

} // namespace

TEST_F(WebContentTest, ReadsAtOffsets) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(ENTRY));
	EXPECT_TRUE(MatchesFixture(reader, 0, 64));
	EXPECT_TRUE(MatchesFixture(reader, 4097, 512));
	EXPECT_TRUE(MatchesFixture(reader, ENTRY_SIZE - 33, 33));
}

TEST_F(WebContentTest, SizeMatchesEntry) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(ENTRY));
	EXPECT_EQ(reader.GetSize(), ENTRY_SIZE);
}

TEST_F(WebContentTest, ReadPastTheEndFails) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(ENTRY));
	std::array<u8, 16> bytes{};
	EXPECT_TRUE(reader.ReadAt(ENTRY_SIZE - bytes.size(), bytes));
	EXPECT_FALSE(reader.ReadAt(ENTRY_SIZE - 8, bytes));
	EXPECT_FALSE(reader.ReadAt(ENTRY_SIZE, std::span<u8>(bytes.data(), 1)));
}

TEST_F(WebContentTest, SecondThreadReadsTheSameBytes) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(ENTRY));
	ASSERT_TRUE(MatchesFixture(reader, 100, 100));
	std::thread::id worker;
	bool matched = false;
	std::thread reading([&] {
		worker = std::this_thread::get_id();
		matched = MatchesFixture(reader, 20000, 4096) && MatchesFixture(reader, ENTRY_SIZE - 7, 7);
	});
	reading.join();
	EXPECT_NE(worker, std::this_thread::get_id());
	EXPECT_TRUE(matched);
}

TEST_F(WebContentTest, ReopenedReaderReadsTheSameEntry) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(ENTRY));
	FileReader again;
	ASSERT_TRUE(again.Open(reader));
	reader = FileReader();
	EXPECT_EQ(again.GetSize(), ENTRY_SIZE);
	EXPECT_TRUE(MatchesFixture(again, 1000, 256));
}

TEST_F(WebContentTest, MissingEntryFailsToOpen) {
	FileReader reader;
	EXPECT_FALSE(reader.OpenContent("WebContentTest/Missing.bin"));
	EXPECT_FALSE(reader.IsOpen());
}

TEST_F(WebContentTest, PackageMountsFromContent) {
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "WebContentTest";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	std::filesystem::create_directories(root / "Assets", ec);
	ASSERT_TRUE(FileSystem::WriteTextFile(Path((root / "Assets" / "Note.txt").generic_string()), "read from a Blob"));
	FileSystem::Mount("project", Path(root.generic_string()));
	AssetDatabase::Initialize();
	SceneSystem::Initialize();
	AssetDatabase::ScanProjectDirectory();
	const Guid guid = AssetDatabase::LookupGuid(Path("project://Assets/Note.txt"));
	ASSERT_TRUE(guid.IsValid());
	Vector<Guid> guids{GetMemoryResource(MemTag::Editor)};
	guids.push_back(guid);
	Vector<u8> package{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(CookOps::CookPackage(CookOps::CookClosure::Of(guids), CookOps::PakWriteDesc{}, package, error)) << error;
	SceneSystem::Terminate();
	AssetDatabase::Terminate();
	std::filesystem::remove_all(root / "Assets", ec);

	constexpr const char* PACKAGE = "WebContentTest/Content.slpak";
	ShalltearTestsAddContent(PACKAGE, package.data(), static_cast<i32>(package.size()));
	AssetDatabase::Initialize();
	SceneSystem::Initialize();
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(PACKAGE));
	EXPECT_TRUE(AssetDatabase::MountPackage(std::move(reader), PACKAGE, error)) << error;
	Asset* loaded = AssetDatabase::LoadAssetByGuid(guid);
	ASSERT_NE(loaded, nullptr);
	EXPECT_EQ(static_cast<TextAsset*>(loaded)->content, "read from a Blob");
	SceneSystem::Terminate();
	AssetDatabase::Terminate();
	FileSystem::Unmount("project");
	ShalltearTestsRemoveContent(PACKAGE);
	std::filesystem::remove_all(root, ec);
}
