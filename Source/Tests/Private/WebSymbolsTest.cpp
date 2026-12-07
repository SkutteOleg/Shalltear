#include "TestsPCH.h"

#include "Web/WebSymbols.h"

#include <string>

using namespace Shalltear;

namespace {

	constexpr std::string_view SymbolMapText = "0:_start\n41:Shalltear::Application::Tick()\n42:Game::Update(float)\r\n43:main\n";

	WebSymbols::SymbolMap Names() {
		WebSymbols::SymbolMap names;
		WebSymbols::ReadSymbolMap(SymbolMapText, names);
		return names;
	}

} // anonymous namespace

TEST(WebSymbolsTest, ChromeLineResolves) {
	constexpr std::string_view line = "    at http://localhost:8123/Build/0123456789abcdef/Game.wasm:wasm-function[42]:0x1a2b";
	WebSymbols::Frame frame;
	ASSERT_TRUE(WebSymbols::ParseLine(line, frame));
	EXPECT_EQ(frame.function, 42u);
	ASSERT_TRUE(frame.hasOffset);
	EXPECT_EQ(frame.offset, 0x1a2bu);
	WebSymbols::Location location;
	ASSERT_TRUE(WebSymbols::Resolve(line, Names(), {}, {}, location));
	EXPECT_EQ(location.function, "Game::Update(float)");
	EXPECT_EQ(WebSymbols::Describe(line, location),
			  "at http://localhost:8123/Build/0123456789abcdef/Game.wasm:wasm-function[42]:0x1a2b -> Game::Update(float)");
}

TEST(WebSymbolsTest, FirefoxLineResolves) {
	constexpr std::string_view line = "@http://localhost:8123/Build/0123456789abcdef/Game.wasm:wasm-function[41]:0x99";
	WebSymbols::Location location;
	ASSERT_TRUE(WebSymbols::Resolve(line, Names(), {}, {}, location));
	EXPECT_EQ(location.function, "Shalltear::Application::Tick()");
}

TEST(WebSymbolsTest, SafariLineResolves) {
	constexpr std::string_view line = "<?>.wasm-function[43]@[wasm code]";
	WebSymbols::Frame frame;
	ASSERT_TRUE(WebSymbols::ParseLine(line, frame));
	EXPECT_EQ(frame.function, 43u);
	EXPECT_FALSE(frame.hasOffset);
	WebSymbols::Location location;
	ASSERT_TRUE(WebSymbols::Resolve(line, Names(), {}, {}, location));
	EXPECT_EQ(location.function, "main");
}

TEST(WebSymbolsTest, UnknownIndexIsLeftAsItIs) {
	WebSymbols::Location location;
	EXPECT_FALSE(WebSymbols::Resolve("    at http://localhost:8123/Game.wasm:wasm-function[999]:0x10", Names(), {}, {}, location));
	EXPECT_FALSE(WebSymbols::Resolve("    at loadGame (http://localhost:8123/index.html:12:3)", Names(), {}, {}, location));
	WebSymbols::Frame frame;
	EXPECT_FALSE(WebSymbols::ParseLine("wasm-function[x]:0x10", frame));
}
