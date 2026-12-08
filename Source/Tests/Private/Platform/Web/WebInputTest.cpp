#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <set>
#include <thread>

using namespace Shalltear;

extern "C" {
void ShalltearTestsDispatchKey(const char* type, const char* key, const char* code, i32 shift);
void ShalltearTestsDispatchPointer(const char* type, const char* pointerType, i32 id, i32 x, i32 y, f32 pressure);
void ShalltearTestsDispatchMousePointer(const char* type, i32 button, i32 buttons, i32 x, i32 y);
void ShalltearTestsDispatchWindowMouseUp(i32 button, i32 buttons);
void ShalltearTestsDispatchWheel(i32 mode, f64 deltaY);
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
void ShalltearTestsPostFull(u32 kind, u32 flags, const i32* values, const f32* axes);
void ShalltearTestsInstallStandIns(i32 refusals, i32 missing);
void ShalltearTestsRemoveStandIns();
void ShalltearTestsReleaseLock();
i32 ShalltearTestsStandInCalls(char* buffer, i32 size);
void ShalltearTestsFakePad(i32 standard);
void ShalltearTestsChurnPads(i32 milliseconds);
void ShalltearTestsRepostFocus();
}

namespace {

	class WebInputTest : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		Handle<Window> _window;

		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
			TestPlatform::PostFocus(_window, true);
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			ShalltearTestsRemoveStandIns();
			ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
			ShalltearTestsRepostFocus();
			WindowSystem::PumpEvents();
			if (_window.IsValid()) {
				WindowSystem::RequestDestroy(_window);
				WindowSystem::PumpEvents();
			}
			WindowSystem::Terminate();
		}

		template <typename Match>
		static const InputEvent* Find(Match match) {
			for (const InputEvent& event : Input::GetFrameEvents()) {
				if (match(event)) {
					return &event;
				}
			}
			return nullptr;
		}

		template <typename Done>
		static bool Within(f64 seconds, Done done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() < seconds) {
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		}

		static Web::PadSnapshot FirstPad() {
			Web::PadSnapshot pads[Web::PAD_SLOTS];
			return Web::ReadPads(pads) ? pads[0] : Web::PadSnapshot{};
		}
	};

} // namespace

TEST_F(WebInputTest, PageKeyReachesInput) {
	ShalltearTestsDispatchKey("keydown", "a", "KeyQ", 0);
	WindowSystem::PumpEvents();
	const InputEvent* down = Find([](const InputEvent& event) { return event.type == InputEventType::KeyDown; });
	ASSERT_NE(down, nullptr);
	EXPECT_EQ(down->key, Key::A);
	EXPECT_EQ(down->scancode, 16);
	EXPECT_EQ(down->window, _window);
	const InputEvent* text = Find([](const InputEvent& event) { return event.type == InputEventType::Text; });
	ASSERT_NE(text, nullptr);
	EXPECT_EQ(text->codepoint, U'a');
	EXPECT_TRUE(Input::IsKeyDown(Key::A));

	ShalltearTestsDispatchKey("keyup", "a", "KeyQ", 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsKeyDown(Key::A));

	ShalltearTestsDispatchKey("keydown", "LaunchMail", "LaunchMail", 0);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Find([](const InputEvent& event) { return event.type == InputEventType::KeyDown; }), nullptr);
	ShalltearTestsDispatchKey("keyup", "LaunchMail", "LaunchMail", 0);
	WindowSystem::PumpEvents();

	ShalltearTestsDispatchKey("keydown", "Shift", "ShiftLeft", 1);
	ShalltearTestsDispatchKey("keydown", "!", "Digit1", 1);
	WindowSystem::PumpEvents();
	const InputEvent* digit = Find([](const InputEvent& event) { return event.type == InputEventType::KeyDown && event.key == Key::D1; });
	ASSERT_NE(digit, nullptr);
	EXPECT_TRUE(HasFlag(digit->mods, KeyMod::Shift));
	const InputEvent* bang = Find([](const InputEvent& event) { return event.type == InputEventType::Text; });
	ASSERT_NE(bang, nullptr);
	EXPECT_EQ(bang->codepoint, U'!');
	ShalltearTestsDispatchKey("keyup", "!", "Digit1", 1);
	ShalltearTestsDispatchKey("keyup", "Shift", "ShiftLeft", 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsKeyDown(Key::LeftShift));
}

TEST_F(WebInputTest, FocusLossReleasesHeldKeys) {
	TestPlatform::PostKey(_window, Key::W, true);
	TestPlatform::PostMouseButton(_window, MouseButton::Left, true, {10, 10});
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsKeyDown(Key::W));
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	TestPlatform::PostFocus(_window, false);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsKeyDown(Key::W));
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::KeyUp && event.key == Key::W; }), nullptr);
}

TEST_F(WebInputTest, PenIsATouch) {
	ShalltearTestsDispatchPointer("pointerdown", "pen", 7, 10, 20, 0.4f);
	WindowSystem::PumpEvents();
	const InputEvent* down = Find([](const InputEvent& event) { return event.type == InputEventType::TouchDown; });
	ASSERT_NE(down, nullptr);
	EXPECT_EQ(down->touchId, 7u);
	EXPECT_EQ(down->mousePosPx, Vec2I(10, 20));
	EXPECT_NEAR(down->pressure, 0.4f, 1e-6f);

	ShalltearTestsDispatchPointer("pointermove", "pen", 7, 14, 26, 0.6f);
	WindowSystem::PumpEvents();
	const InputEvent* moved = Find([](const InputEvent& event) { return event.type == InputEventType::TouchMove; });
	ASSERT_NE(moved, nullptr);
	EXPECT_EQ(moved->mousePosPx, Vec2I(14, 26));

	ShalltearTestsDispatchPointer("pointerup", "pen", 7, 14, 26, 0.0f);
	WindowSystem::PumpEvents();
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::TouchUp && event.touchId == 7u; }), nullptr);
}

TEST_F(WebInputTest, WheelScaleMatchesDesktop) {
	ShalltearTestsDispatchWheel(0, 100.0);
	WindowSystem::PumpEvents();
	const InputEvent* pixels = Find([](const InputEvent& event) { return event.type == InputEventType::MouseWheel; });
	ASSERT_NE(pixels, nullptr);
	EXPECT_FLOAT_EQ(pixels->wheel.y, -1.0f);
	EXPECT_FLOAT_EQ(pixels->wheel.x, 0.0f);

	ShalltearTestsDispatchWheel(1, -3.0);
	WindowSystem::PumpEvents();
	const InputEvent* lines = Find([](const InputEvent& event) { return event.type == InputEventType::MouseWheel; });
	ASSERT_NE(lines, nullptr);
	EXPECT_FLOAT_EQ(lines->wheel.y, 1.0f);

	TestPlatform::PostMouseWheel(_window, Vec2(0.0f, 2.0f), {5, 5});
	WindowSystem::PumpEvents();
	const InputEvent* posted = Find([](const InputEvent& event) { return event.type == InputEventType::MouseWheel; });
	ASSERT_NE(posted, nullptr);
	EXPECT_FLOAT_EQ(posted->wheel.y, 2.0f);
}

TEST_F(WebInputTest, GamepadSnapshotIsConsistent) {
	ShalltearTestsChurnPads(400);
	ASSERT_TRUE(Within(2.0, [] { return FirstPad().buttons[0] >= 1.0f; }));
	u32 consistent = 0;
	u32 torn = 0;
	std::set<f32> passes;
	for (u32 read = 0; read < 10000; ++read) {
		Web::PadSnapshot pads[Web::PAD_SLOTS];
		if (!Web::ReadPads(pads)) {
			continue;
		}
		++consistent;
		for (const Web::PadSnapshot& pad : pads) {
			for (f32 value : pad.buttons) {
				torn += value != pad.buttons[0] ? 1u : 0u;
			}
			for (f32 value : pad.axes) {
				torn += value != pad.buttons[0] ? 1u : 0u;
			}
		}
		passes.insert(pads[0].buttons[0]);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(450));
	EXPECT_EQ(torn, 0u);
	EXPECT_GT(consistent, 0u);
	EXPECT_GT(passes.size(), 2u);
}

TEST_F(WebInputTest, NonStandardPadIgnoredWithOneLine) {
	ShalltearTestsInstallStandIns(0, 0);
	ShalltearTestsFakePad(0);
	ASSERT_TRUE(Within(3.0, [] { return FirstPad().connected; }));
	WindowSystem::PumpEvents();
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::GetGamepad(0).connected);
	EXPECT_EQ(_log.Delivered().Count("gamepad 0 has no standard mapping"), 1u) << _log.Delivered().Joined();

	ShalltearTestsRemoveStandIns();
	ShalltearTestsInstallStandIns(0, 0);
	ShalltearTestsFakePad(1);
	ASSERT_TRUE(Within(3.0, [] { return FirstPad().standard; }));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetGamepad(0).connected);
	EXPECT_TRUE(Input::GetGamepad(0).IsDown(GamepadButton::South));
	EXPECT_GT(Input::GetGamepad(0).GetAxis(GamepadAxis::LeftX), 0.3f);
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::GamepadConnected; }), nullptr);

	ShalltearTestsRemoveStandIns();
	ASSERT_TRUE(Within(3.0, [] { return !FirstPad().connected; }));
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::GetGamepad(0).connected);
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::GamepadDisconnected; }), nullptr);
}

TEST_F(WebInputTest, ChordedMouseButtonsPressAndReleaseIndependently) {
	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Right));

	// chorded second button reports as pointermove with updated buttons bitmask
	ShalltearTestsDispatchMousePointer("pointermove", 2, 3, 12, 10);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Right));

	// releasing first button while second stays held reports as pointermove
	ShalltearTestsDispatchMousePointer("pointermove", 0, 2, 14, 10);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Right));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::MouseUp && event.button == MouseButton::Left; }), nullptr);

	ShalltearTestsDispatchMousePointer("pointerup", 2, 0, 14, 10);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Right));
}

TEST_F(WebInputTest, MouseMoveReconcilesReleasedButton) {
	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	// synthetic PostMouseMove without Buttons flag preserves drag state
	TestPlatform::PostMouseMove(_window, {12, 10});
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	// real pointermove with buttons == 0 reconciles missed pointerup
	ShalltearTestsDispatchMousePointer("pointermove", -1, 0, 16, 12);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::MouseUp && event.button == MouseButton::Left; }), nullptr);

	// locked raw-delta pointermove with Buttons flag also reconciles missed pointerup
	ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::PointerLock), 1, 0);
	TestPlatform::PostMouseButton(_window, MouseButton::Left, true, {16, 12});
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	const i32 values[Web::RECORD_VALUES] = {18, 12, 1, static_cast<i32>(Web::PointerType::Mouse), 0, 0};
	const f32 axes[Web::RECORD_VALUES] = {0.0f, 3.0f, -2.0f, 0.0f, 0.0f, 0.0f};
	ShalltearTestsPostFull(static_cast<u32>(Web::RecordKind::PointerMove), static_cast<u32>(Web::InputFlag::Buttons), values, axes);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::MouseUp && event.button == MouseButton::Left; }), nullptr);
	ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::PointerLock), 0, 0);
	WindowSystem::PumpEvents();
}

TEST_F(WebInputTest, WindowMouseUpAndLostCaptureReleaseMouseButtons) {
	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	ShalltearTestsDispatchWindowMouseUp(0, 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::MouseUp && event.button == MouseButton::Left; }), nullptr);

	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	ShalltearTestsDispatchMousePointer("lostpointercapture", 0, 0, 10, 10);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_NE(Find([](const InputEvent& event) { return event.type == InputEventType::MouseUp && event.button == MouseButton::Left; }), nullptr);
}

TEST_F(WebInputTest, PointerLockLossAndReacquireDoNotStickMouseButtons) {
	auto standInCalls = [] {
		char buffer[256];
		return ShalltearTestsStandInCalls(buffer, static_cast<i32>(sizeof(buffer))) > 0 ? str(buffer) : str();
	};
	ShalltearTestsInstallStandIns(0, 0);
	_window->SetCursorMode(CursorMode::Locked);
	ASSERT_TRUE(Within(2.0, [&] {
		WindowSystem::PumpEvents();
		return standInCalls() == "requestPointerLock";
	})) << standInCalls();
	WindowSystem::PumpEvents();

	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	ShalltearTestsReleaseLock();
	ASSERT_TRUE(Within(2.0, [&] {
		WindowSystem::PumpEvents();
		return !_window->IsFocused();
	}));
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));

	// resume click with dropped pointerup re-locks without sticking the button
	ShalltearTestsDispatchMousePointer("pointerdown", 0, 1, 10, 10);
	ASSERT_TRUE(Within(2.0, [&] {
		WindowSystem::PumpEvents();
		return _window->IsFocused();
	})) << standInCalls();
	EXPECT_EQ(standInCalls(), "requestPointerLock,requestPointerLock");
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));

	_window->SetCursorMode(CursorMode::Normal);
	ASSERT_TRUE(Within(2.0, [&] {
		WindowSystem::PumpEvents();
		return standInCalls() == "requestPointerLock,requestPointerLock,exitPointerLock";
	})) << standInCalls();
}

TEST_F(WebInputTest, SameBatchFocusBounceAndVisibilityLossReleaseHeldInput) {
	TestPlatform::PostKey(_window, Key::W, true);
	TestPlatform::PostMouseButton(_window, MouseButton::Left, true, {10, 10});
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsKeyDown(Key::W));
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	TestPlatform::PostFocus(_window, false);
	TestPlatform::PostFocus(_window, true);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(_window->IsFocused());
	EXPECT_FALSE(Input::IsKeyDown(Key::W));
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));

	TestPlatform::PostMouseButton(_window, MouseButton::Left, true, {10, 10});
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));

	ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 0, 0);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
}
