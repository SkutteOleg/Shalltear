#include "TestsPCH.h"

#include "DeviceLossHarness.h"

#include "Platform/Services.h"
#include "Platform/Web/WebBridge.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <chrono>
#include <thread>

using namespace Shalltear;

extern "C" {
void ShalltearTestsInstallStandIns(i32 refusals, i32 missing);
void ShalltearTestsRemoveStandIns();
void ShalltearTestsPostValues(u32 kind, i32 first, i32 second, i32 third, i32 fourth);
i32 ShalltearTestsStandInCalls(char* buffer, i32 size);
i32 ShalltearTestsReadDialog(char* buffer, i32 size);
void ShalltearTestsCloseDialog();
}

namespace {

	str StandInCalls() {
		char buffer[512];
		return ShalltearTestsStandInCalls(buffer, static_cast<i32>(sizeof(buffer))) > 0 ? str(buffer) : str();
	}

	bool WaitForCalls(const str& calls) {
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < std::chrono::seconds(3)) {
			if (StandInCalls() == calls) {
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}

} // namespace

TEST(WebServicesTest, MissingAPIReportsNotHere) {
	DeviceLossTest::ScopedLog log;
	ShalltearTestsInstallStandIns(0, 0);
	EXPECT_TRUE(Platform::Services::HasVibrator());
	Platform::Services::Vibrate(0.25f, 1.0f);
	Platform::Services::SetKeepAwake(true);
	EXPECT_TRUE(Platform::Services::OpenURL("https://example.com/"));
	EXPECT_TRUE(WaitForCalls("vibrate 250,wakeLock,open https://example.com/")) << StandInCalls();
	Platform::Services::SetKeepAwake(false);
	ShalltearTestsRemoveStandIns();

	ShalltearTestsInstallStandIns(0, 1);
	EXPECT_FALSE(Platform::Services::HasVibrator());
	EXPECT_FALSE(Platform::Services::HasSensor(Platform::Services::Sensor::Accelerometer));
	EXPECT_FALSE(Platform::Services::HasSensor(Platform::Services::Sensor::Gyroscope));
	Platform::Services::Vibrate(0.25f, 1.0f);
	Platform::Services::SetKeepAwake(true);
	Platform::Services::SetSensorsEnabled(true);
	EXPECT_EQ(Platform::Services::ReadSensor(Platform::Services::Sensor::Accelerometer), Vec3());
	Platform::Services::SetSensorsEnabled(false);
	EXPECT_EQ(log.Delivered().Count("this browser can't keep the screen awake"), 1u) << log.Delivered().Joined();
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ(StandInCalls(), "");
	ShalltearTestsRemoveStandIns();
}

TEST(WebServicesTest, ErrorDialogOpensOverThePage) {
	char text[256] = {};
	EXPECT_EQ(ShalltearTestsReadDialog(text, static_cast<i32>(sizeof(text))), 0);
	EXPECT_TRUE(Application::ShowErrorDialog("Caf\xC3\xA9", "No <b>driver</b>\nUpdate it"));
	EXPECT_EQ(ShalltearTestsReadDialog(text, static_cast<i32>(sizeof(text))), 1);
	EXPECT_STREQ(text, "Caf\xC3\xA9|No <b>driver</b>\nUpdate it|OK");
	ShalltearTestsCloseDialog();
	const auto start = std::chrono::steady_clock::now();
	while (ShalltearTestsReadDialog(text, static_cast<i32>(sizeof(text))) != 0 && std::chrono::steady_clock::now() - start < std::chrono::seconds(3)) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_EQ(ShalltearTestsReadDialog(text, static_cast<i32>(sizeof(text))), 0);
}

TEST(WebServicesTest, InsetsReachTheSafeArea) {
	WindowSystem::Initialize();
	const Platform::Services::Insets before = Platform::Services::GetInsets();
	ShalltearTestsPostValues(static_cast<u32>(Web::RecordKind::Insets), 10, 20, 30, 40);
	WindowSystem::PumpEvents();
	const Platform::Services::Insets insets = Platform::Services::GetInsets();
	EXPECT_EQ(insets.left, 10);
	EXPECT_EQ(insets.top, 20);
	EXPECT_EQ(insets.right, 30);
	EXPECT_EQ(insets.bottom, 40);
	Platform::Services::PostInsets(before);
	WindowSystem::Terminate();
}
