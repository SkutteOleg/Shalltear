#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Android/AndroidInput.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Window.h"

#include "Input/InputInternal.h"
#include "Window/WindowInternal.h"

using namespace Shalltear;

namespace {

	i32 Code(Android::KeyCode code) {
		return static_cast<i32>(code);
	}

	void Post(const Android::Record& record) {
		Android::GetBridge().GetQueue().Post(record);
	}

	Android::Record Focus(bool focused) {
		Android::Record record;
		record.kind = Android::RecordKind::Focus;
		record.value = focused ? 1 : 0;
		return record;
	}

	Android::Record Device(i32 device, bool connected) {
		Android::Record record;
		record.kind = connected ? Android::RecordKind::GamepadAdded : Android::RecordKind::GamepadRemoved;
		record.input.device = device;
		return record;
	}

	Android::Record PadKey(i32 device, Android::KeyCode code, bool down) {
		Android::Record record;
		record.kind = Android::RecordKind::GamepadKey;
		record.input.device = device;
		record.input.code = Code(code);
		record.input.down = down;
		return record;
	}

	Android::Record PadAxes(i32 device, Android::PadAxis axis, f32 value) {
		Android::Record record;
		record.kind = Android::RecordKind::GamepadAxes;
		record.input.device = device;
		record.input.axes[static_cast<size_t>(axis)] = value;
		return record;
	}

	Android::Record KeyRecord(Android::KeyCode code, bool down, i32 metaState = 0, i32 character = 0, i32 repeat = 0) {
		Android::Record record;
		record.kind = Android::RecordKind::Key;
		record.input.code = Code(code);
		record.input.down = down;
		record.input.metaState = metaState;
		record.input.character = character;
		record.input.repeat = repeat;
		return record;
	}

	Android::Record Mouse(Android::MouseAction action, i32 button, Vec2 positionPx, Vec2 scroll = {}) {
		Android::Record record;
		record.kind = Android::RecordKind::Mouse;
		record.input.action = static_cast<i32>(action);
		record.input.code = button;
		record.input.axes[0] = positionPx.x;
		record.input.axes[1] = positionPx.y;
		record.input.axes[2] = scroll.x;
		record.input.axes[3] = scroll.y;
		return record;
	}

	u32 Count(InputEventType type) {
		u32 count = 0;
		for (const InputEvent& event : Input::GetFrameEvents()) {
			count += event.type == type ? 1 : 0;
		}
		return count;
	}

	class AndroidInputTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
			Post(Focus(true));
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			WindowSystem::Terminate();
		}

		Handle<Window> _window;
	};

	class AndroidGamepadTest : public AndroidInputTest {};

} // namespace

TEST(AndroidKeyMapTest, LettersDigitsAndBack) {
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::A)), Key::A);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::A) + 7), Key::H);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::Z)), Key::Z);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::D0)), Key::D0);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::D9)), Key::D9);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::F12)), Key::F12);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::Numpad9)), Key::Kp9);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::Back)), Key::Escape);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::Escape)), Key::Escape);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::Del)), Key::Backspace);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::ForwardDel)), Key::Delete);
	EXPECT_EQ(Android::KeyFromKeyCode(Code(Android::KeyCode::ButtonA)), Key::Unknown);
	EXPECT_EQ(Android::KeyFromKeyCode(0), Key::Unknown);
	EXPECT_EQ(Android::KeyFromKeyCode(-1), Key::Unknown);
	EXPECT_EQ(Android::KeyFromKeyCode(1000), Key::Unknown);
	EXPECT_EQ(Android::ModsFromMetaState(Android::META_SHIFT_ON | Android::META_CTRL_ON), KeyMod::Shift | KeyMod::Ctrl);
	EXPECT_EQ(Android::ModsFromMetaState(Android::META_ALT_ON | Android::META_META_ON), KeyMod::Alt | KeyMod::Super);
	EXPECT_EQ(Android::ModsFromMetaState(0x100000), KeyMod::None);
}

TEST(AndroidTextStateTest, UTF16OffsetsBecomeCodePoints) {
	const std::u16string units = u"a\U0001F600b\U0001F601c";
	ASSERT_EQ(units.size(), 7u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 0), 0u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 1), 1u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 2), 2u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 3), 2u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 4), 3u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 6), 4u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 7), 5u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, 99), 5u);
	EXPECT_EQ(Android::CodePointsBeforeUTF16(units, -1), 0u);

	const str utf8 = Android::UTF16ToUTF8(units);
	EXPECT_EQ(utf8, "a\xF0\x9F\x98\x80"
					"b\xF0\x9F\x98\x81"
					"c");
	EXPECT_EQ(Android::UTF8ToUTF16(utf8), units);
	const i32 expected[] = {0, 1, 3, 4, 6, 7, 7};
	for (u32 codePoints = 0; codePoints < std::size(expected); ++codePoints) {
		EXPECT_EQ(Android::UTF16Before(utf8, codePoints), expected[codePoints]);
		EXPECT_EQ(Android::CodePointsBeforeUTF16(units, Android::UTF16Before(utf8, codePoints)), std::min(codePoints, 5u));
	}
	EXPECT_EQ(Android::UTF16ToUTF8(u"\xD800x"), "\xEF\xBF\xBDx");
}

TEST(AndroidTextStateTest, KeysTypeInProcessWithoutApp) {
	if (Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "an app has an input method (run without --package)";
	}
	EXPECT_FALSE(TextInput::UsesSharedState());
}

TEST_F(AndroidGamepadTest, SlotsFollowConnectOrder) {
	Post(Device(31, true));
	Post(Device(7, true));
	Post(Device(31, true));
	Post(PadKey(12, Android::KeyCode::ButtonA, true));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(0).connected);
	EXPECT_TRUE(Input::GetGamepad(1).connected);
	EXPECT_TRUE(Input::GetGamepad(2).connected);
	EXPECT_FALSE(Input::GetGamepad(3).connected);
	EXPECT_EQ(Count(InputEventType::GamepadConnected), 3u);
	EXPECT_TRUE(Input::GetGamepad(2).IsDown(GamepadButton::South));
	EXPECT_FALSE(Input::GetGamepad(0).IsDown(GamepadButton::South));

	Post(PadKey(7, Android::KeyCode::ButtonSelect, true));
	Post(PadAxes(7, Android::PadAxis::LeftY, -1.0f));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(1).IsDown(GamepadButton::Back));
	EXPECT_FLOAT_EQ(Input::GetGamepad(1).GetAxis(GamepadAxis::LeftY), 1.0f);
	EXPECT_FLOAT_EQ(Input::GetGamepad(1).GetAxis(GamepadAxis::LeftX), 0.0f);
	Post(PadAxes(7, Android::PadAxis::HatX, 1.0f));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(1).IsDown(GamepadButton::DpadRight));
	EXPECT_TRUE(Input::GetGamepad(1).IsDown(GamepadButton::Back));
}

TEST_F(AndroidGamepadTest, DisconnectFreesTheSlot) {
	Post(Device(31, true));
	Post(Device(7, true));
	WindowSystem::PumpEvents();
	Post(Device(31, false));
	Post(Device(55, false));
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::GetGamepad(0).connected);
	EXPECT_TRUE(Input::GetGamepad(1).connected);
	EXPECT_EQ(Count(InputEventType::GamepadDisconnected), 1u);

	Post(Device(40, true));
	Post(PadKey(40, Android::KeyCode::ButtonB, true));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(0).connected);
	EXPECT_TRUE(Input::GetGamepad(0).IsDown(GamepadButton::East));
	EXPECT_FALSE(Input::GetGamepad(1).IsDown(GamepadButton::East));
}

TEST_F(AndroidGamepadTest, FocusLossDropsHeldButtons) {
	Post(PadKey(7, Android::KeyCode::ButtonY, true));
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::GetGamepad(0).IsDown(GamepadButton::North));
	Post(Focus(false));
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::GetGamepad(0).IsDown(GamepadButton::North));
	Post(Focus(true));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(0).connected);
	EXPECT_FALSE(Input::GetGamepad(0).IsDown(GamepadButton::North));
}

TEST_F(AndroidInputTest, TouchRecordsFillTheTable) {
	EXPECT_TRUE(_window->IsFocused());
	TestPlatform::PostTouch(_window, 0, TouchPhase::Began, {40, 30});
	ASSERT_EQ(Input::GetTouches().size(), 1u);
	EXPECT_EQ(Input::GetTouches()[0].positionPx, Vec2I(40, 30));
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	WindowSystem::PumpEvents();

	TestPlatform::PostTouch(_window, 0, TouchPhase::Moved, {40, 30});
	EXPECT_EQ(Input::GetTouches()[0].phase, TouchPhase::Stationary);
	EXPECT_EQ(Count(InputEventType::TouchMove), 0u);
	Android::Record fraction;
	fraction.kind = Android::RecordKind::Touch;
	fraction.input.action = static_cast<i32>(Android::TouchAction::Move);
	fraction.input.axes[0] = 52.7f;
	fraction.input.axes[1] = 30.2f;
	fraction.input.axes[2] = 0.5f;
	Post(fraction);
	WindowBackend::Pump();
	EXPECT_EQ(Input::GetTouches()[0].phase, TouchPhase::Moved);
	EXPECT_EQ(Input::GetTouches()[0].positionPx, Vec2I(52, 30));
	EXPECT_FLOAT_EQ(Input::GetTouches()[0].pressure, 0.5f);

	TestPlatform::PostFocus(_window, false);
	WindowSystem::PumpEvents();
	ASSERT_EQ(Input::GetTouches().size(), 1u);
	EXPECT_EQ(Input::GetTouches()[0].phase, TouchPhase::Canceled);
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
}

TEST_F(AndroidInputTest, FocusBeforeTheWindowReachesIt) {
	WindowSystem::Terminate();
	WindowSystem::Initialize();
	Post(Focus(true));
	WindowSystem::PumpEvents();
	_window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(_window.IsValid());
	EXPECT_FALSE(_window->IsFocused());
	WindowSystem::PumpEvents();
	EXPECT_TRUE(_window->IsFocused());
	EXPECT_EQ(WindowSystem::GetFocusedWindow(), _window);
}

TEST_F(AndroidInputTest, BackPostsEscape) {
	Android::Record back;
	back.kind = Android::RecordKind::Back;
	Post(back);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::WasKeyPressed(Key::Escape));
	EXPECT_TRUE(Input::WasKeyReleased(Key::Escape));
	EXPECT_FALSE(Input::IsKeyDown(Key::Escape));
}

TEST_F(AndroidInputTest, KeysPostText) {
	Post(KeyRecord(Android::KeyCode::A, true, Android::META_SHIFT_ON, 'A'));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsKeyDown(Key::A));
	const std::span<const InputEvent> events = Input::GetFrameEvents();
	ASSERT_EQ(events.size(), 2u);
	EXPECT_EQ(events[0].type, InputEventType::KeyDown);
	EXPECT_EQ(events[0].mods, KeyMod::Shift);
	EXPECT_EQ(events[1].type, InputEventType::Text);
	EXPECT_EQ(events[1].codepoint, U'A');

	Post(KeyRecord(Android::KeyCode::A, true, Android::META_SHIFT_ON, 'A', 1));
	Post(KeyRecord(Android::KeyCode::Space, true, Android::META_CTRL_ON, ' '));
	Post(KeyRecord(Android::KeyCode::Grave, true, 0, static_cast<i32>(0x80000060u)));
	WindowSystem::PumpEvents();
	EXPECT_EQ(Count(InputEventType::Text), 1u);
	EXPECT_TRUE(Input::GetFrameEvents()[0].repeat);
	EXPECT_FALSE(Input::WasKeyPressed(Key::A));

	Post(KeyRecord(Android::KeyCode::A, false));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::WasKeyReleased(Key::A));
	EXPECT_EQ(Count(InputEventType::Text), 0u);
}

TEST_F(AndroidInputTest, MouseRecordsDriveThePointer) {
	Post(Mouse(Android::MouseAction::Move, 0, {100.5f, 50.0f}));
	WindowSystem::PumpEvents();
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(100, 50));
	Post(Mouse(Android::MouseAction::Press, Android::BUTTON_SECONDARY, {100.0f, 50.0f}));
	Post(Mouse(Android::MouseAction::Press, 0x20, {100.0f, 50.0f}));
	Post(Mouse(Android::MouseAction::Scroll, 0, {100.0f, 50.0f}, {0.0f, -1.0f}));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Right));
	EXPECT_EQ(Count(InputEventType::MouseDown), 1u);
	EXPECT_EQ(Input::GetMouseWheel(), Vec2(0.0f, -1.0f));
	EXPECT_TRUE(Input::GetTouches().empty());
	Post(Mouse(Android::MouseAction::Release, Android::BUTTON_SECONDARY, {120.0f, 60.0f}));
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Right));
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(120, 60));
}

TEST_F(AndroidInputTest, LockedPointerMovesOnlyTheDelta) {
	Post(Mouse(Android::MouseAction::Move, 0, {40.0f, 30.0f}));
	WindowSystem::PumpEvents();
	_window->SetCursorMode(CursorMode::Locked);
	Post(Mouse(Android::MouseAction::Move, 0, {90.0f, 80.0f}));
	Post(Mouse(Android::MouseAction::Relative, 0, {5.0f, -3.0f}));
	Post(Mouse(Android::MouseAction::Relative, 0, {2.0f, 1.0f}));
	WindowSystem::PumpEvents();
	EXPECT_EQ(Input::GetMouseDelta(), Vec2(7.0f, -2.0f));
	EXPECT_EQ(Count(InputEventType::MouseMove), 0u);
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(40, 30));
	Post(Mouse(Android::MouseAction::Press, Android::BUTTON_PRIMARY, {300.0f, 300.0f}));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(40, 30));
	Post(Mouse(Android::MouseAction::Release, Android::BUTTON_PRIMARY, {300.0f, 300.0f}));
	WindowSystem::PumpEvents();
	_window->SetCursorMode(CursorMode::Normal);
	Post(Mouse(Android::MouseAction::Relative, 0, {9.0f, 9.0f}));
	WindowSystem::PumpEvents();
	EXPECT_EQ(Input::GetMouseDelta(), Vec2());
}

TEST_F(AndroidInputTest, AppSharesTextWithInputMethod) {
	if (!Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "no activity (run with android_run.py --package)";
	}
	EXPECT_TRUE(TextInput::UsesSharedState());
}
