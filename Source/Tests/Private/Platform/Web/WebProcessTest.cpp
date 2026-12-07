#include "TestsPCH.h"

#include "Platform/Process.h"

#include "Shalltear/Core/Log.h"

#include <chrono>
#include <string>
#include <thread>
#include <utility>

using namespace Shalltear;

extern "C" {
i32 ShalltearTestsPageLanguage(char* buffer, i32 size);
i32 ShalltearTestsLastConsoleLine(char* buffer, i32 size);
i32 ShalltearTestsPagePrinted(const char* text);
}

namespace {

	str LastConsoleLine() {
		char buffer[512];
		return ShalltearTestsLastConsoleLine(buffer, static_cast<i32>(sizeof(buffer))) > 0 ? str(buffer) : str();
	}

	bool PagePrinted(const str& text) {
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < std::chrono::seconds(5)) {
			if (ShalltearTestsPagePrinted(text.c_str()) != 0) {
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	}

} // namespace

TEST(WebProcessTest, LanguageIsNotEmpty) {
	char buffer[128];
	const i32 length = ShalltearTestsPageLanguage(buffer, static_cast<i32>(sizeof(buffer)));
	ASSERT_GT(length, 0);
	const str language = Platform::GetUserLanguage();
	EXPECT_FALSE(language.empty());
	EXPECT_EQ(language, str(buffer));
}

TEST(WebProcessTest, LogLineReachesTheConsole) {
	const std::pair<LogLevel, const char*> levels[] = {
		{LogLevel::Trace, "debug"},
		{LogLevel::Debug, "debug"},
		{LogLevel::Info, "info"},
		{LogLevel::Warn, "warn"},
		{LogLevel::Error, "error"},
		{LogLevel::Fatal, "error"},
	};
	for (const auto& [level, function] : levels) {
		const str line = "[Test] console probe at level " + std::to_string(static_cast<int>(level));
		Platform::WriteSystemLog(level, line);
		EXPECT_EQ(LastConsoleLine(), str(function) + " " + line);
	}
	Platform::WriteFatalSystemLog("[Test] fatal console probe");
	EXPECT_EQ(LastConsoleLine(), "error [Test] fatal console probe");
}

TEST(WebProcessTest, LogLineReachesThePage) {
	const str warning = "[Test] page probe warning " + std::to_string(Platform::GetThreadId());
	const str information = "[Test] page probe line " + std::to_string(Platform::GetThreadId());
	Platform::WriteSystemLog(LogLevel::Warn, warning);
	Platform::WriteSystemLog(LogLevel::Info, information);
	EXPECT_TRUE(PagePrinted(warning));
	EXPECT_TRUE(PagePrinted(information));
}
