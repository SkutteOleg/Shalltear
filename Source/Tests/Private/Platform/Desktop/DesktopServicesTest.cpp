#include "TestsPCH.h"

#include "Platform/Services.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Haptics.h"
#include "Shalltear/Core/MotionSensors.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Permissions.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Window.h"

using namespace Shalltear;

namespace {

	class AnswerLog : public Object {
	public:
		Vector<PermissionAnsweredEvent> answers{GetMemoryResource(MemTag::Debug)};

		void OnAnswered(const PermissionAnsweredEvent& event) { answers.push_back(event); }
	};

} // anonymous namespace

TEST(ScreenSafeAreaTest, DefaultsToTheWindow) {
	if (!TestPlatform::HasDisplay()) {
		GTEST_SKIP() << "no display in this process";
	}
	WindowSystem::Initialize();
	WindowDesc desc;
	desc.title = "ScreenSafeAreaTest";
	desc.clientSize = {320, 240};
	desc.flags = WindowFlags::Hidden;
	const Handle<Window> window = WindowSystem::Create(desc);
	ASSERT_TRUE(window.IsValid());
	const Vec2I size = window->GetClientSize();

	const RectI whole = Screen::GetSafeArea();
	EXPECT_EQ(whole.position, Vec2I(0, 0));
	EXPECT_EQ(whole.size, size);

	Platform::Services::PostInsets({10, 20, 30, 40});
	const RectI inset = Screen::GetSafeArea();
	EXPECT_EQ(inset.position, Vec2I(10, 20));
	EXPECT_EQ(inset.size, Vec2I(size.x - 40, size.y - 60));

	Platform::Services::PostInsets({size.x, size.y, size.x, size.y});
	EXPECT_EQ(Screen::GetSafeArea().size, Vec2I(0, 0));
	Platform::Services::PostInsets({});

	EXPECT_EQ(Screen::GetOrientation(), size.y > size.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft);
	Screen::SetOrientation(ScreenOrientation::PortraitUpsideDown);
	Screen::SetKeepAwake(true);
	Screen::SetKeepAwake(false);
	EXPECT_EQ(Screen::GetOrientation(), size.y > size.x ? ScreenOrientation::Portrait : ScreenOrientation::LandscapeLeft);
	WindowSystem::Terminate();
}

TEST(HapticsTest, NotAvailableDoesNothing) {
	EXPECT_FALSE(Haptics::IsAvailable());
	Haptics::Vibrate(0.2f, 1.0f);
	Haptics::Vibrate(-1.0f, 2.0f);
	Haptics::Cancel();
}

TEST(PermissionsTest, DesktopGrantsEach) {
	EXPECT_EQ(Permissions::GetStatus("android.permission.CAMERA"), PermissionStatus::Granted);
	EXPECT_EQ(Permissions::GetStatus(""), PermissionStatus::Denied);
	AnswerLog log;
	PermissionEvents::Answered.Subscribe(EventBus::GetGlobal(), Handle<AnswerLog>(&log), &AnswerLog::OnAnswered);
	Permissions::Request("android.permission.RECORD_AUDIO");
	Permissions::Request("");
	EventBus::GetGlobal().UnsubscribeAll(log.GetInstanceId());
	ASSERT_EQ(log.answers.size(), 2u);
	EXPECT_EQ(log.answers[0].name, "android.permission.RECORD_AUDIO");
	EXPECT_EQ(log.answers[0].status, PermissionStatus::Granted);
	EXPECT_EQ(log.answers[1].status, PermissionStatus::Denied);
}

TEST(MotionSensorsTest, DisabledReadsZero) {
	EXPECT_FALSE(MotionSensors::HasAccelerometer());
	EXPECT_FALSE(MotionSensors::HasGyroscope());
	EXPECT_EQ(MotionSensors::GetAcceleration(), Vec3{});
	EXPECT_EQ(MotionSensors::GetRotationRate(), Vec3{});
	MotionSensors::SetEnabled(true);
	EXPECT_EQ(MotionSensors::GetAcceleration(), Vec3{});
	MotionSensors::SetEnabled(false);
}

TEST(OpenURLTest, EmptyURLOpensNothing) {
	EXPECT_FALSE(Application::OpenURL(""));
}
