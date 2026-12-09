#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/NativeFile.h"
#include "Platform/Process.h"
#include "Platform/Services.h"
#include "Platform/iOS/iOSBridge.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Input/Input.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include <cstdio>

namespace {

	using namespace Shalltear;

	class iOSLifecycleProbe : public Object {
	public:
		u32 suspended = 0;
		u32 resumed = 0;
		u32 memoryLow = 0;

		void OnSuspended(const ApplicationSuspendingEvent&) { ++suspended; }
		void OnResumed(const ApplicationResumedEvent&) { ++resumed; }
		void OnMemoryLow(const ApplicationMemoryLowEvent&) { ++memoryLow; }
	};

	TEST(iOSPlatformTest, KeyMapTranslatesCommonUsageCodes) {
		EXPECT_EQ(iOS::KeyFromUsageCode(0x04), Key::A);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x1D), Key::Z);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x1E), Key::D1);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x27), Key::D0);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x28), Key::Enter);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x29), Key::Escape);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x2C), Key::Space);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x4F), Key::Right);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x50), Key::Left);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x51), Key::Down);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x52), Key::Up);
		EXPECT_EQ(iOS::KeyFromUsageCode(0xE1), Key::LeftShift);
		EXPECT_EQ(iOS::KeyFromUsageCode(0x999), Key::Unknown);
	}

	TEST(iOSPlatformTest, ApplicationHostProvidesMetalLayerAndWindow) {
		ASSERT_TRUE(iOS::IsApplicationRunning());
		EXPECT_NE(iOS::GetMetalLayer(), nullptr);
		EXPECT_NE(iOS::GetUIWindow(), nullptr);
		EXPECT_NE(iOS::GetRootViewController(), nullptr);

		const Vec2I drawable = iOS::GetDrawableSizePx();
		EXPECT_GT(drawable.x, 0);
		EXPECT_GT(drawable.y, 0);
		EXPECT_GT(iOS::GetContentScale(), 0.0f);
		EXPECT_GT(iOS::GetDisplayRefreshRate(), 0.0f);
	}

	TEST(iOSPlatformTest, WindowCreatesUIKitSurfaceAndMetalSwapChain) {
		WindowSystem::Initialize();
		WindowDesc desc;
		desc.title = "iOSProbe";
		Handle<Window> window = WindowSystem::Create(desc);
		ASSERT_TRUE(window.IsValid());

		const NativeWindowHandle native = window->GetNativeHandle();
		EXPECT_EQ(native.system, NativeWindowSystem::UIKit);
		EXPECT_NE(native.window, nullptr);
		EXPECT_GT(window->GetClientSize().x, 0);
		EXPECT_GT(window->GetClientSize().y, 0);

		RHI::DeviceDesc deviceDesc;
		deviceDesc.enableValidation = false;
		RHI::Device* device = RHI::Device::Create(deviceDesc);
		ASSERT_NE(device, nullptr);

		RHI::NativeSwapChainDesc swapDesc;
		swapDesc.window = native;
		swapDesc.sizePx = window->GetClientSize();
		swapDesc.vsync = true;
		RHI::SwapChain* swapChain = device->CreateSwapChainForWindow(swapDesc);
		ASSERT_NE(swapChain, nullptr);

		device->BeginFrame();
		const RHI::TextureHandle image = swapChain->AcquireNextImage();
		EXPECT_TRUE(image.IsValid());
		device->EndFrame();
		swapChain->Present();
		device->WaitIdle();

		device->DestroySwapChain(swapChain);
		RHI::Device::Destroy(device);
		WindowSystem::RequestDestroy(window);
		WindowSystem::PumpEvents();
		WindowSystem::Terminate();
	}

	TEST(iOSPlatformTest, LifecycleAndTouchEventsDispatch) {
		WindowSystem::Initialize();
		WindowDesc desc;
		Handle<Window> window = WindowSystem::Create(desc);
		ASSERT_TRUE(window.IsValid());

		iOSLifecycleProbe probe;
		EventBus& bus = EventBus::GetGlobal();
		ApplicationEvents::Suspending.Subscribe(bus, Handle<iOSLifecycleProbe>(&probe), &iOSLifecycleProbe::OnSuspended);
		ApplicationEvents::Resumed.Subscribe(bus, Handle<iOSLifecycleProbe>(&probe), &iOSLifecycleProbe::OnResumed);
		ApplicationEvents::MemoryLow.Subscribe(bus, Handle<iOSLifecycleProbe>(&probe), &iOSLifecycleProbe::OnMemoryLow);

		iOS::OnAppBackgroundChanged(true);
		EXPECT_EQ(probe.suspended, 1u);
		EXPECT_TRUE(WindowInternal::GetState().suspended);

		iOS::OnAppBackgroundChanged(false);
		EXPECT_EQ(probe.resumed, 1u);
		EXPECT_FALSE(WindowInternal::GetState().suspended);

		iOS::OnAppMemoryLow();
		EXPECT_EQ(probe.memoryLow, 1u);

		WindowSystem::PumpEvents();
		TestPlatform::PostTouch(window, 7, TouchPhase::Began, {120, 240});
		EXPECT_EQ(Input::GetTouches().size(), 1u);
		TestPlatform::PostTouch(window, 7, TouchPhase::Ended, {120, 240});

		bus.UnsubscribeAll(probe.GetInstanceId());
		WindowSystem::RequestDestroy(window);
		WindowSystem::PumpEvents();
		WindowSystem::Terminate();
	}

	TEST(iOSPlatformTest, UserDataAndBundleContentResolve) {
		EXPECT_FALSE(Platform::GetUserDataDirectory().empty());
		EXPECT_FALSE(Platform::GetUserHomeDirectory().empty());
		EXPECT_FALSE(Platform::GetExecutablePath().empty());

		u64 base = 0;
		u64 size = 0;
		void* license = Platform::OpenContentFile("LICENSE.txt", base, size);
		ASSERT_NE(license, nullptr);
		EXPECT_EQ(base, 0u);
		EXPECT_GT(size, 0u);
		Platform::CloseFile(license);
	}

	class PrintLogSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			if (event.level >= LogLevel::Warn) {
				std::printf("[log %s] %s\n", event.category.c_str(), event.message.c_str());
				std::fflush(stdout);
			}
		}
		void Flush() override { std::fflush(stdout); }
	};

	TEST(iOSPlatformTest, PrebuiltMSLShaderCompilesOnMetal) {
		auto sink = std::make_shared<PrintLogSink>();
		LogManager::AddSink(sink);

		const std::filesystem::path engineAssets = std::filesystem::current_path() / "EngineAssets";
		FileSystem::Mount("engine", Path(engineAssets.generic_string()));
		AssetDatabase::Initialize();
		RHI::DeviceDesc deviceDesc;
		deviceDesc.enableValidation = false;
		RHI::Device* device = RHI::Device::Create(deviceDesc);
		ASSERT_NE(device, nullptr);
		std::printf("%s", device->BuildReport().c_str());
		std::fflush(stdout);

		const Guid guid = AssetDatabase::EnsureAssetIdentity(Path("engine://Shaders/UI.hlsl"));
		ASSERT_TRUE(guid.IsValid());
		Asset* loaded = AssetDatabase::LoadAssetByGuid(guid);
		ASSERT_NE(loaded, nullptr);
		auto* shader = static_cast<ShaderAsset*>(loaded);
		EXPECT_EQ(shader->target, ShaderTarget::MSL);
		ASSERT_GT(shader->variants.size(), 0u);

		RHI::GraphicsPipelineDesc pipeDesc;
		pipeDesc.vertexCode = shader->variants[0].vertexCode;
		pipeDesc.pixelCode = shader->variants[0].pixelCode;
		pipeDesc.colorFormats[0] = RHI::Format::RGBA16Float;
		pipeDesc.colorFormatCount = 1;
		pipeDesc.debugName = "iOSUIProbe";
		RHI::PipelineHandle pipeline = device->CreateGraphicsPipeline(pipeDesc);
		EXPECT_TRUE(pipeline.IsValid());
		if (pipeline.IsValid()) {
			device->DestroyResource(pipeline);
		}

		RHI::Device::Destroy(device);
		AssetDatabase::Terminate();
		FileSystem::Unmount("engine");
		LogManager::RemoveSink(sink);
	}

} // namespace
