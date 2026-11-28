#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/MotionSensors.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Permissions.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <cmath>
#include <thread>

using namespace Shalltear;

namespace {

	class AnswerLog : public Object {
	public:
		Vector<PermissionAnsweredEvent> answers{GetMemoryResource(MemTag::Debug)};

		void OnAnswered(const PermissionAnsweredEvent& event) { answers.push_back(event); }
	};

	template <typename Done>
	bool PumpUntil(Done done, int polls = 200) {
		for (int poll = 0; poll < polls && !done(); ++poll) {
			WindowSystem::WaitEvents(0.05);
			WindowSystem::PumpEvents();
		}
		return done();
	}

	class AndroidServicesFixture : public ::testing::Test {
	protected:
		Handle<Window> _window;
		bool _initialized = false;

		void SetUp() override {
			if (!Android::GetVM()) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			WindowSystem::Initialize();
			_initialized = true;
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(PumpUntil([this] { return _window.IsValid() && _window->IsVisible(); }));
		}

		void TearDown() override {
			if (_initialized) {
				MotionSensors::SetEnabled(false);
				WindowSystem::Terminate();
			}
		}

		static void PostInsets(i32 left, i32 top, i32 right, i32 bottom) {
			Android::Record record;
			record.kind = Android::RecordKind::Insets;
			record.input.axes[0] = static_cast<f32>(left);
			record.input.axes[1] = static_cast<f32>(top);
			record.input.axes[2] = static_cast<f32>(right);
			record.input.axes[3] = static_cast<f32>(bottom);
			Android::GetBridge().GetQueue().Post(record);
			WindowSystem::PumpEvents();
		}
	};

	class AndroidInsetsTest : public AndroidServicesFixture {};

	class AndroidSensorTest : public AndroidServicesFixture {};

	class AndroidPermissionTest : public AndroidServicesFixture {};

} // anonymous namespace

TEST_F(AndroidInsetsTest, CutoutShrinksTheSafeArea) {
	const Vec2I size = _window->GetClientSize();
	PostInsets(0, 0, 0, 0);
	EXPECT_EQ(Screen::GetSafeArea().size, size);
	PostInsets(0, 120, 0, 48);
	const RectI safe = Screen::GetSafeArea();
	EXPECT_EQ(safe.Top(), 120);
	EXPECT_EQ(safe.Left(), 0);
	EXPECT_EQ(safe.size, Vec2I(size.x, size.y - 168));
	PostInsets(0, 0, 0, 0);
}

TEST_F(AndroidSensorTest, ReadsThePostedAcceleration) {
	if (!MotionSensors::HasAccelerometer()) {
		GTEST_SKIP() << "no accelerometer on this device";
	}
	EXPECT_EQ(MotionSensors::GetAcceleration(), Vec3{});
	MotionSensors::SetEnabled(true);
	ASSERT_TRUE(PumpUntil([] { return MotionSensors::GetAcceleration().Length() > 1.0f; }, 100));
	EXPECT_NEAR(MotionSensors::GetAcceleration().Length(), 9.81f, 2.0f);
	MotionSensors::SetEnabled(false);
	EXPECT_EQ(MotionSensors::GetAcceleration(), Vec3{});
}

TEST_F(AndroidPermissionTest, AnswerReachesTheEvent) {
	AnswerLog log;
	PermissionEvents::Answered.Subscribe(EventBus::GetGlobal(), Handle<AnswerLog>(&log), &AnswerLog::OnAnswered);

	auto* posted = New<Android::PermissionRecord>(MemTag::Platform);
	posted->name = "android.permission.POST_NOTIFICATIONS";
	posted->granted = true;
	Android::Record record;
	record.kind = Android::RecordKind::PermissionAnswered;
	record.pointer = posted;
	Android::GetBridge().GetQueue().Post(record);
	WindowSystem::PumpEvents();
	ASSERT_EQ(log.answers.size(), 1u);
	EXPECT_EQ(log.answers[0].name, "android.permission.POST_NOTIFICATIONS");
	EXPECT_EQ(log.answers[0].status, PermissionStatus::Granted);

	EXPECT_EQ(Permissions::GetStatus("android.permission.CAMERA"), PermissionStatus::NotAsked);
	Permissions::Request("android.permission.CAMERA");
	ASSERT_TRUE(PumpUntil([&log] { return log.answers.size() >= 2; }));
	EventBus::GetGlobal().UnsubscribeAll(log.GetInstanceId());
	EXPECT_EQ(log.answers[1].name, "android.permission.CAMERA");
	EXPECT_EQ(log.answers[1].status, PermissionStatus::Denied);
	EXPECT_EQ(Permissions::GetStatus("android.permission.CAMERA"), PermissionStatus::Denied);
}
