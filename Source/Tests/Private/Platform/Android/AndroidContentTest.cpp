#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Process.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace Shalltear;

namespace {

	constexpr const char* STORED = "AndroidContentTest/Stored.bin";
	constexpr const char* COMPRESSED = "AndroidContentTest/Compressed.bin";
	constexpr u64 STORED_SIZE = 70001;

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

	class MessageSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard<std::mutex> lock(_mutex);
			_messages.push_back(event.message);
		}
		void Flush() override {}

		bool Saw(std::string_view text) const {
			std::lock_guard<std::mutex> lock(_mutex);
			for (const str& message : _messages) {
				if (message == text) {
					return true;
				}
			}
			return false;
		}
	private:
		mutable std::mutex _mutex;
		std::vector<str> _messages;
	};

	class AndroidContentTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!Android::GetAssetManager()) {
				GTEST_SKIP() << "no asset manager (run with android_run.py --package)";
			}
		}
	};

	class AndroidProcessTest : public AndroidContentTest {};

} // namespace

TEST_F(AndroidContentTest, ReadsAtOffsets) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(STORED));
	EXPECT_TRUE(MatchesFixture(reader, 0, 64));
	EXPECT_TRUE(MatchesFixture(reader, 4097, 512));
	EXPECT_TRUE(MatchesFixture(reader, STORED_SIZE - 33, 33));
}

TEST_F(AndroidContentTest, SizeMatchesEntry) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(STORED));
	EXPECT_EQ(reader.GetSize(), STORED_SIZE);
}

TEST_F(AndroidContentTest, ReadPastTheEntryFails) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(STORED));
	std::array<u8, 16> bytes{};
	EXPECT_TRUE(reader.ReadAt(STORED_SIZE - bytes.size(), bytes));
	EXPECT_FALSE(reader.ReadAt(STORED_SIZE - 8, bytes));
	EXPECT_FALSE(reader.ReadAt(STORED_SIZE, std::span<u8>(bytes.data(), 1)));
}

TEST_F(AndroidContentTest, ReopenedReaderReadsTheSameEntry) {
	FileReader reader;
	ASSERT_TRUE(reader.OpenContent(STORED));
	FileReader again;
	ASSERT_TRUE(again.Open(reader));
	reader = FileReader();
	EXPECT_EQ(again.GetSize(), STORED_SIZE);
	EXPECT_TRUE(MatchesFixture(again, 1000, 256));
}

TEST_F(AndroidContentTest, CompressedEntryIsRefused) {
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	auto sink = std::make_shared<MessageSink>();
	LogManager::AddSink(sink);
	FileReader reader;
	EXPECT_FALSE(reader.OpenContent(COMPRESSED));
	LogManager::Terminate();
	JobSystem::Terminate();
	EXPECT_FALSE(reader.IsOpen());
	EXPECT_TRUE(sink->Saw("'AndroidContentTest/Compressed.bin' is compressed inside the package. Store it uncompressed."));
}

TEST_F(AndroidContentTest, MissingEntryFailsToOpen) {
	FileReader reader;
	EXPECT_FALSE(reader.OpenContent("AndroidContentTest/Missing.bin"));
	EXPECT_FALSE(reader.IsOpen());
}

TEST_F(AndroidProcessTest, UserDataIsWritable) {
	const str folder = FileSystem::GetUserDataDirectory().ToString();
	ASSERT_FALSE(folder.empty());
	const std::filesystem::path file = std::filesystem::path(folder) / "AndroidProcessTest.txt";
	{
		std::ofstream out(file);
		out << "written";
	}
	std::ifstream in(file);
	std::string text;
	std::getline(in, text);
	in.close();
	EXPECT_EQ(text, "written");
	EXPECT_TRUE(std::filesystem::remove(file));
}

TEST_F(AndroidProcessTest, LanguageComesFromTheConfiguration) {
	const str language = Platform::GetUserLanguage();
	ASSERT_GE(language.size(), 2u);
	EXPECT_TRUE(std::islower(static_cast<unsigned char>(language[0])));
	EXPECT_TRUE(language.size() == 2 || (language.size() == 5 && language[2] == '-'));
}
