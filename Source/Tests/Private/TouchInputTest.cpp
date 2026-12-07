#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Window.h"

#include "Input/InputInternal.h"

using namespace Shalltear;

namespace {

	class TouchInputTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			if (!TestPlatform::PostsInput()) {
				GTEST_SKIP() << "no posted input in this process";
			}
			WindowDesc desc;
			desc.title = "TouchInputTest";
			desc.clientSize = {320, 240};
			desc.flags = WindowFlags::Hidden;
			_window = WindowSystem::Create(desc);
			ASSERT_TRUE(_window.IsValid());
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			WindowSystem::Terminate();
		}

		static const Touch* Find(u32 id) {
			for (const Touch& touch : Input::GetTouches()) {
				if (touch.id == id) {
					return &touch;
				}
			}
			return nullptr;
		}

		static u32 Count(InputEventType type) {
			u32 count = 0;
			for (const InputEvent& event : Input::GetFrameEvents()) {
				count += event.type == type ? 1 : 0;
			}
			return count;
		}

		Handle<Window> _window;
	};

} // namespace

TEST_F(TouchInputTest, DownMoveUpFillsTheTable) {
	TestPlatform::PostTouch(_window, 7, TouchPhase::Began, {10, 10});
	ASSERT_NE(Find(7), nullptr);
	EXPECT_EQ(Find(7)->phase, TouchPhase::Began);
	EXPECT_EQ(Find(7)->positionPx, Vec2I(10, 10));
	EXPECT_TRUE(Input::HasTouchScreen());

	WindowSystem::PumpEvents();
	ASSERT_NE(Find(7), nullptr);
	EXPECT_EQ(Find(7)->phase, TouchPhase::Stationary);

	TestPlatform::PostTouch(_window, 7, TouchPhase::Moved, {14, 12});
	EXPECT_EQ(Find(7)->phase, TouchPhase::Moved);
	EXPECT_EQ(Find(7)->deltaPx, Vec2(4.0f, 2.0f));

	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 7, TouchPhase::Ended, {14, 12});
	ASSERT_NE(Find(7), nullptr);
	EXPECT_EQ(Find(7)->phase, TouchPhase::Ended);
	EXPECT_EQ(Count(InputEventType::TouchUp), 1u);
}

TEST_F(TouchInputTest, TwoFingersKeepTheirIds) {
	TestPlatform::PostTouch(_window, 3, TouchPhase::Began, {10, 10});
	TestPlatform::PostTouch(_window, 9, TouchPhase::Began, {200, 100});
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 9, TouchPhase::Moved, {210, 100});
	ASSERT_EQ(Input::GetTouches().size(), 2u);
	EXPECT_EQ(Find(3)->positionPx, Vec2I(10, 10));
	EXPECT_EQ(Find(3)->phase, TouchPhase::Stationary);
	EXPECT_EQ(Find(9)->positionPx, Vec2I(210, 100));
	EXPECT_EQ(Find(9)->phase, TouchPhase::Moved);
}

TEST_F(TouchInputTest, EndedTouchLastsOneFrame) {
	TestPlatform::PostTouch(_window, 1, TouchPhase::Began, {5, 5});
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 1, TouchPhase::Ended, {5, 5});
	EXPECT_NE(Find(1), nullptr);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Find(1), nullptr);
	EXPECT_TRUE(Input::GetTouches().empty());
}

TEST_F(TouchInputTest, CancelEndsEachTouch) {
	TestPlatform::PostTouch(_window, 1, TouchPhase::Began, {5, 5});
	TestPlatform::PostTouch(_window, 2, TouchPhase::Began, {50, 5});
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 1, TouchPhase::Canceled, {5, 5});
	TestPlatform::PostTouch(_window, 2, TouchPhase::Canceled, {50, 5});
	EXPECT_EQ(Find(1)->phase, TouchPhase::Canceled);
	EXPECT_EQ(Find(2)->phase, TouchPhase::Canceled);
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	WindowSystem::PumpEvents();
	EXPECT_TRUE(Input::GetTouches().empty());
}

TEST_F(TouchInputTest, FirstTouchMovesThePointer) {
	TestPlatform::PostTouch(_window, 4, TouchPhase::Began, {40, 30});
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(40, 30));
	const std::span<const InputEvent> events = Input::GetFrameEvents();
	ASSERT_EQ(events.size(), 3u);
	EXPECT_EQ(events[0].type, InputEventType::TouchDown);
	EXPECT_EQ(events[1].type, InputEventType::MouseMove);
	EXPECT_EQ(events[2].type, InputEventType::MouseDown);

	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 4, TouchPhase::Moved, {60, 35});
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(60, 35));
	TestPlatform::PostTouch(_window, 4, TouchPhase::Ended, {60, 35});
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_TRUE(Input::WasMouseButtonReleased(MouseButton::Left));
}

TEST_F(TouchInputTest, SecondTouchDoesNot) {
	TestPlatform::PostTouch(_window, 4, TouchPhase::Began, {40, 30});
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 5, TouchPhase::Began, {200, 200});
	TestPlatform::PostTouch(_window, 5, TouchPhase::Moved, {210, 210});
	EXPECT_EQ(Input::GetMousePosition(_window), Vec2I(40, 30));
	EXPECT_EQ(Count(InputEventType::MouseMove), 0u);
	TestPlatform::PostTouch(_window, 5, TouchPhase::Ended, {210, 210});
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
}

TEST_F(TouchInputTest, ReusedIdStartsANewTouch) {
	TestPlatform::PostTouch(_window, 0, TouchPhase::Began, {10, 10});
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 0, TouchPhase::Ended, {10, 10});
	TestPlatform::PostTouch(_window, 0, TouchPhase::Began, {90, 50});
	TestPlatform::PostTouch(_window, 0, TouchPhase::Moved, {95, 50});
	const std::span<const Touch> touches = Input::GetTouches();
	ASSERT_EQ(touches.size(), 2u);
	EXPECT_EQ(touches[0].phase, TouchPhase::Ended);
	EXPECT_EQ(touches[0].positionPx, Vec2I(10, 10));
	EXPECT_EQ(touches[1].phase, TouchPhase::Began);
	EXPECT_EQ(touches[1].positionPx, Vec2I(95, 50));
	EXPECT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	WindowSystem::PumpEvents();
	ASSERT_EQ(Input::GetTouches().size(), 1u);
	EXPECT_EQ(Input::GetTouches()[0].phase, TouchPhase::Stationary);
}

TEST_F(TouchInputTest, EmulationOffLeavesTheMouseAlone) {
	Input::SetTouchPointerEmulation(false);
	EXPECT_FALSE(Input::GetTouchPointerEmulation());
	TestPlatform::PostTouch(_window, 4, TouchPhase::Began, {40, 30});
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
	EXPECT_EQ(Count(InputEventType::MouseDown), 0u);
	EXPECT_EQ(Input::GetTouches().size(), 1u);
}

TEST_F(TouchInputTest, FocusLossCancelsTouches) {
	TestPlatform::PostFocus(_window, true);
	WindowSystem::PumpEvents();
	TestPlatform::PostTouch(_window, 4, TouchPhase::Began, {40, 30});
	WindowSystem::PumpEvents();
	ASSERT_TRUE(Input::IsMouseButtonDown(MouseButton::Left));
	TestPlatform::PostFocus(_window, false);
	WindowSystem::PumpEvents();
	ASSERT_NE(Find(4), nullptr);
	EXPECT_EQ(Find(4)->phase, TouchPhase::Canceled);
	EXPECT_FALSE(Input::IsMouseButtonDown(MouseButton::Left));
}

TEST_F(TouchInputTest, PointerRouteBlocksTouches) {
	TestPlatform::PostTouch(_window, 4, TouchPhase::Began, {40, 30});
	InputInternal::SetApplicationFocused(true);
	{
		InputInternal::GameplayTickScope open;
		EXPECT_EQ(Input::GetTouches().size(), 1u);
	}
	{
		Input::SetGameplayPointerRouted(false);
		InputInternal::GameplayTickScope scope;
		EXPECT_TRUE(Input::GetTouches().empty());
		EXPECT_EQ(Count(InputEventType::TouchDown), 0u);
	}
	Input::SetGameplayPointerRouted(true);
	EXPECT_EQ(Input::GetTouches().size(), 1u);
}
