#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Platform/Web/WebBridge.h"
#include "Window/FramePacing.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Input.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

using namespace Shalltear;

extern "C" {
i32 ShalltearTestsReloaded();
i32 ShalltearTestsWrittenBack();
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
void ShalltearTestsRepostSize();
void ShalltearTestsRepostFocus();
void ShalltearTestsTypeLater(i32 records, i32 delayMs);
i32 ShalltearTestsPending();
}

namespace {

	f64 SecondsSince(std::chrono::steady_clock::time_point start) {
		return std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
	}

	class LifecycleLog : public Object {
	public:
		int suspending = 0;
		int resumed = 0;

		void Subscribe() {
			ApplicationEvents::Suspending.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(this), &LifecycleLog::OnSuspending);
			ApplicationEvents::Resumed.Subscribe(EventBus::GetGlobal(), Handle<LifecycleLog>(this), &LifecycleLog::OnResumed);
		}

		~LifecycleLog() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnSuspending(const ApplicationSuspendingEvent&) { ++suspending; }
		void OnResumed(const ApplicationResumedEvent&) { ++resumed; }
	};

	class WebLifecycleTest : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		Handle<Window> _window;

		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			ShalltearTestsRepostSize();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
			TestPlatform::PostFocus(_window, true);
			WindowSystem::PumpEvents();
		}

		void TearDown() override {
			ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
			ShalltearTestsRepostFocus();
			WindowSystem::PumpEvents();
			if (_window.IsValid()) {
				WindowSystem::RequestDestroy(_window);
				WindowSystem::PumpEvents();
			}
			WindowSystem::Terminate();
		}
	};

} // namespace

TEST_F(WebLifecycleTest, HiddenRecordSetsSuspended) {
	auto log = MakeShared<LifecycleLog>();
	log->Subscribe();
	const u32 visibility = static_cast<u32>(Web::RecordKind::Visibility);
	const i32 change = static_cast<i32>(Web::VisibilityCause::VisibilityChange);
	const i32 transition = static_cast<i32>(Web::VisibilityCause::PageTransition);

	ShalltearTestsPostRecord(visibility, 0, change);
	WindowSystem::PumpEvents();
	EXPECT_TRUE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->suspending, 1);
	ShalltearTestsPostRecord(visibility, 0, transition);
	WindowSystem::PumpEvents();
	EXPECT_EQ(log->suspending, 1);

	ShalltearTestsPostRecord(visibility, 1, change);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->resumed, 1);

	ShalltearTestsPostRecord(visibility, 0, transition);
	ShalltearTestsPostRecord(visibility, 1, transition);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::GetState().suspended);
	EXPECT_EQ(log->suspending, 2);
	EXPECT_EQ(log->resumed, 2);
}

TEST_F(WebLifecycleTest, DiscardedDataIsReadAtRestart) {
	const str file = (std::filesystem::path(FileSystem::GetUserDataDirectory().ToString()) / "WebLifecycleTest.Discard.txt").generic_string();
	if (ShalltearTestsReloaded() != 0) {
		std::ifstream in(file.c_str(), std::ios::binary);
		const str text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		EXPECT_EQ(text, "written before the tab was discarded");
		return;
	}
	const i32 before = ShalltearTestsWrittenBack();
	{
		std::ofstream out(file.c_str(), std::ios::binary | std::ios::trunc);
		out << "written before the tab was discarded";
	}
	const auto start = std::chrono::steady_clock::now();
	while (ShalltearTestsWrittenBack() == before && SecondsSince(start) < 5.0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	EXPECT_GT(ShalltearTestsWrittenBack(), before);
}

TEST_F(WebLifecycleTest, KeysTypedDuringLoadArriveInOrder) {
	constexpr u32 RECORDS = 4000;
	Web::Ring& ring = Web::GetRing();
	const u32 droppedBefore = ring.dropped.load();
	ShalltearTestsTypeLater(static_cast<i32>(RECORDS), 100);
	std::this_thread::sleep_for(std::chrono::milliseconds(1000));
	EXPECT_GE(ring.written.load() - ring.read.load() + static_cast<u32>(ShalltearTestsPending()), RECORDS);

	u32 seen = 0;
	bool ordered = true;
	const auto start = std::chrono::steady_clock::now();
	while (seen < RECORDS && SecondsSince(start) < 5.0) {
		WindowSystem::PumpEvents();
		for (const InputEvent& event : Input::GetFrameEvents()) {
			if (event.type != InputEventType::KeyDown && event.type != InputEventType::KeyUp) {
				continue;
			}
			const Key expected = static_cast<Key>(static_cast<u32>(Key::A) + (seen / 2) % 26);
			const bool down = seen % 2 == 0;
			ordered = ordered && event.key == expected && (event.type == InputEventType::KeyDown) == down;
			++seen;
		}
	}
	EXPECT_EQ(seen, RECORDS);
	EXPECT_TRUE(ordered);
	EXPECT_EQ(ring.dropped.load(), droppedBefore);
}

TEST_F(WebLifecycleTest, LossWhileHiddenRecoversWhenShown) {
	if (!TestPlatform::PresentsFrames()) {
		GTEST_SKIP() << "this browser can't present a WebGPU canvas";
	}
	RHI::DeviceDesc desc;
	desc.headless = true;
	RHI::Device* device = RHI::Device::Create(desc);
	if (!device) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	RHI::NativeSwapChainDesc chainDesc;
	chainDesc.window = _window->GetNativeHandle();
	chainDesc.sizePx = _window->GetClientSize();
	RHI::SwapChain* chain = device->CreateSwapChainForWindow(chainDesc);
	ASSERT_NE(chain, nullptr);

	const u32 visibility = static_cast<u32>(Web::RecordKind::Visibility);
	ShalltearTestsPostRecord(visibility, 0, 0);
	WindowSystem::PumpEvents();
	ASSERT_TRUE(WindowInternal::GetState().suspended);
	device->SimulateLoss();
	EXPECT_TRUE(device->IsLost());

	FramePacer pacer(true);
	u32 hiddenFrames = 0;
	auto start = std::chrono::steady_clock::now();
	while (SecondsSince(start) < 0.3) {
		hiddenFrames += pacer.BeginFrame() ? 1 : 0;
	}
	EXPECT_EQ(hiddenFrames, 0u);

	ShalltearTestsPostRecord(visibility, 1, 0);
	bool recovered = false;
	u32 shownFrames = 0;
	start = std::chrono::steady_clock::now();
	while (SecondsSince(start) < 2.0 && shownFrames < 3) {
		if (!pacer.BeginFrame()) {
			continue;
		}
		if (device->IsLost()) {
			recovered = device->Recover();
		}
		RHI::CommandList& cmd = *device->BeginFrame();
		const RHI::TextureHandle image = chain->AcquireNextImage();
		if (image.IsValid()) {
			cmd.TransitionTexture(image, RHI::ResourceState::RenderTarget);
			RHI::RenderPassDesc::Attachment color;
			color.texture = image;
			color.clearColor = Color::Green();
			RHI::RenderPassDesc pass;
			pass.colorAttachments = {&color, 1};
			cmd.BeginRenderPass(pass);
			cmd.EndRenderPass();
		}
		device->EndFrame();
		if (image.IsValid()) {
			chain->Present();
			++shownFrames;
		}
	}
	EXPECT_TRUE(recovered);
	EXPECT_FALSE(device->IsLost());
	EXPECT_EQ(shownFrames, 3u);
	EXPECT_EQ(_log.Delivered().Count("device rebuilt"), 1u) << _log.Delivered().Joined();
	device->DestroySwapChain(chain);
	RHI::Device::Destroy(device);
}
