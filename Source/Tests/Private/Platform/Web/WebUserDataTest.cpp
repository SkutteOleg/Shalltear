#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace Shalltear;

extern "C" {
i32 ShalltearTestsWrittenBack();
i32 ShalltearTestsReloaded();
}

namespace {

	str UserDataFile(const char* name) {
		return (std::filesystem::path(FileSystem::GetUserDataDirectory().ToString()) / name).generic_string();
	}

} // namespace

TEST(WebUserDataTest, UserDataIsWritable) {
	ASSERT_EQ(FileSystem::GetUserDataDirectory().ToString(), "/user");
	const str file = UserDataFile("WebUserDataTest.Writable.txt");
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

TEST(WebUserDataTest, FileSurvivesAReload) {
	const str file = UserDataFile("WebUserDataTest.Reload.txt");
	if (ShalltearTestsReloaded() != 0) {
		std::ifstream in(file);
		std::string text;
		std::getline(in, text);
		EXPECT_EQ(text, "written before the reload");
		return;
	}
	const i32 before = ShalltearTestsWrittenBack();
	{
		std::ofstream out(file);
		out << "written before the reload";
	}
	const auto start = std::chrono::steady_clock::now();
	while (ShalltearTestsWrittenBack() == before && std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_GT(ShalltearTestsWrittenBack(), before);
}
