#include "TestsPCH.h"

#include "Platform/Web/Window/WebKeyMap.h"

using namespace Shalltear;

TEST(WebKeyMapTest, LetterFollowsTheLayout) {
	EXPECT_EQ(Web::KeyFromEvent("KeyQ", U'a'), Key::A);
	EXPECT_EQ(Web::KeyFromEvent("KeyA", U'q'), Key::Q);
	EXPECT_EQ(Web::KeyFromEvent("KeyZ", U'Y'), Key::Y);
	EXPECT_EQ(Web::KeyFromEvent("KeyQ", static_cast<char32_t>(0x0439)), Key::Q);
	EXPECT_EQ(Web::KeyFromEvent("Digit1", U'&'), Key::D1);
	EXPECT_EQ(Web::KeyFromEvent("Digit2", U'2'), Key::D2);
	EXPECT_EQ(Web::KeyFromEvent("Numpad1", U'1'), Key::Kp1);
	EXPECT_EQ(Web::KeyFromEvent("Semicolon", U'm'), Key::M);
}

TEST(WebKeyMapTest, UnknownCodeIsIgnored) {
	EXPECT_EQ(Web::KeyFromEvent("", 0), Key::Unknown);
	EXPECT_EQ(Web::KeyFromEvent("", U'a'), Key::Unknown);
	EXPECT_EQ(Web::KeyFromEvent("LaunchMail", 0), Key::Unknown);
	EXPECT_EQ(Web::KeyFromEvent("IntlRo", U'\\'), Key::Unknown);
	EXPECT_EQ(Web::ScancodeFromCode("LaunchMail"), 0);
	EXPECT_TRUE(Web::CodeOfKey(Key::Unknown).empty());
}

TEST(WebKeyMapTest, FunctionKeysMapByPosition) {
	EXPECT_EQ(Web::KeyFromEvent("F1", 0), Key::F1);
	EXPECT_EQ(Web::KeyFromEvent("F24", 0), Key::F24);
	EXPECT_EQ(Web::KeyFromEvent("ArrowLeft", 0), Key::Left);
	EXPECT_EQ(Web::KeyFromEvent("ShiftRight", 0), Key::RightShift);
	EXPECT_EQ(Web::KeyFromEvent("MetaLeft", 0), Key::LeftSuper);
	EXPECT_EQ(Web::KeyFromEvent("NumpadEnter", 0), Key::KpEnter);
	EXPECT_EQ(Web::ScancodeFromCode("KeyA"), 0x1E);
	EXPECT_EQ(Web::ScancodeFromCode("Escape"), 1);
	EXPECT_EQ(Web::ScancodeFromCode("ArrowUp"), 103);
	for (u16 value = static_cast<u16>(Key::A); value < static_cast<u16>(Key::Count); ++value) {
		const Key key = static_cast<Key>(value);
		const std::string_view code = Web::CodeOfKey(key);
		ASSERT_FALSE(code.empty()) << ToString(key);
		EXPECT_EQ(Web::KeyFromEvent(code, 0), key) << code;
		EXPECT_NE(Web::ScancodeFromCode(code), 0) << code;
	}
}
