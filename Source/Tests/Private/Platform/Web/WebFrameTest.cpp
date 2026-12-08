#include "TestsPCH.h"

#include "Checkout.h"
#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Graphics/FrameCapture.h"
#include "Graphics/PresentPolicy.h"
#include "Platform/Web/WebBridge.h"
#include "Window/FramePacing.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Graphics/PrimitiveMesh.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <numeric>
#include <vector>

using namespace Shalltear;

extern "C" {
void ShalltearTestsPostRecord(u32 kind, i32 first, i32 second);
void ShalltearTestsPostLater(u32 kind, i32 first, i32 delayMs);
void ShalltearTestsHoldFrames(i32 hold);
i32 ShalltearTestsCountSubmits();
void ShalltearTestsRepostSize();
void ShalltearTestsMeasureRefresh();
i32 ShalltearTestsSaveFile(const char* name, const u8* bytes, i32 size);
}

namespace {

	namespace fs = std::filesystem;

	f64 SecondsSince(std::chrono::steady_clock::time_point start) {
		return std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
	}

	struct Texel {
		i32 r = 0;
		i32 g = 0;
		i32 b = 0;
	};

	Texel TexelAt(const std::vector<u8>& pixels, Vec2I size, RHI::Format format, i32 x, i32 y) {
		const size_t at = (static_cast<size_t>(y) * size.x + x) * 4;
		const bool bgra = format == RHI::Format::BGRA8Unorm;
		return {pixels[at + (bgra ? 2 : 0)], pixels[at + 1], pixels[at + (bgra ? 0 : 2)]};
	}

	class WebFrameTest : public ::testing::Test {
	protected:
		DeviceLossTest::ScopedLog _log;
		Handle<Window> _window;
		RHI::Device* _device = nullptr;
		RHI::SwapChain* _chain = nullptr;

		void SetUp() override {
			WindowSystem::Initialize();
			WindowSystem::PumpEvents();
			ShalltearTestsRepostSize();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
			if (!TestPlatform::PresentsFrames()) {
				GTEST_SKIP() << "this browser can't present a WebGPU canvas";
			}
		}

		void TearDown() override {
			ShalltearTestsHoldFrames(0);
			ShalltearTestsPostRecord(static_cast<u32>(Web::RecordKind::Visibility), 1, 0);
			WindowSystem::PumpEvents();
			if (_device) {
				if (_chain) {
					_device->DestroySwapChain(_chain);
				}
				RHI::Device::Destroy(_device);
			}
			if (_window.IsValid()) {
				WindowSystem::RequestDestroy(_window);
				WindowSystem::PumpEvents();
			}
			WindowSystem::Terminate();
		}

		bool MakeChain() {
			RHI::DeviceDesc desc;
			desc.headless = true;
			_device = RHI::Device::Create(desc);
			if (!_device) {
				return false;
			}
			RHI::NativeSwapChainDesc chainDesc;
			chainDesc.window = _window->GetNativeHandle();
			chainDesc.sizePx = _window->GetClientSize();
			_chain = _device->CreateSwapChainForWindow(chainDesc);
			return _chain != nullptr;
		}

		f32 WaitForRefresh() {
			if (_window->GetMonitor().refreshRate <= 0.0f) {
				ShalltearTestsMeasureRefresh();
			}
			const auto start = std::chrono::steady_clock::now();
			while (_window->GetMonitor().refreshRate <= 0.0f && SecondsSince(start) < 5.0) {
				WindowSystem::WaitEvents(0.05);
			}
			return _window->GetMonitor().refreshRate;
		}

		RHI::FrameSync Frame(Color clear, std::vector<u8>* pixels = nullptr) {
			RHI::CommandList& cmd = *_device->BeginFrame();
			const RHI::TextureHandle image = _chain->AcquireNextImage();
			if (image.IsValid()) {
				cmd.TransitionTexture(image, RHI::ResourceState::RenderTarget);
				RHI::RenderPassDesc::Attachment color;
				color.texture = image;
				color.clearColor = clear;
				RHI::RenderPassDesc pass;
				pass.colorAttachments = {&color, 1};
				cmd.BeginRenderPass(pass);
				cmd.EndRenderPass();
				cmd.TransitionTexture(image, RHI::ResourceState::TransferSrc);
			}
			_device->EndFrame();
			if (!image.IsValid()) {
				return {};
			}
			if (pixels) {
				const Vec2I size = _device->GetTextureSize(image);
				pixels->assign(static_cast<size_t>(size.x) * size.y * 4, 0);
				_device->ReadbackTexture(image, *pixels);
			}
			_chain->Present();
			RHI::SwapChain* presented[] = {_chain};
			return RHI::SyncFrame(presented, 1.0 / 60.0, 0);
		}

		Texel CenterOf(const std::vector<u8>& pixels) const {
			const Vec2I size = _chain->GetSize();
			return TexelAt(pixels, size, _chain->GetFormat(), size.x / 2, size.y / 2);
		}
	};

	class RenderStack {
	public:
		RenderStack() {
			static std::atomic<u64> counter{0};
			_root = fs::temp_directory_path() / ("shalltear_web_frame_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			const fs::path engineAssets = Checkout::Find("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mountedEngine = true;
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
		}

		~RenderStack() {
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			if (_mountedEngine) {
				FileSystem::Unmount("engine");
			}
			FileSystem::Unmount("project");
			Settings::Terminate();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		RenderStack(const RenderStack&) = delete;
		RenderStack& operator=(const RenderStack&) = delete;

		static void Frame() {
			WindowSystem::PumpEvents();
			SceneSystem::UpdateAll();
			FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
			RenderSystem::RenderAll();
		}
	private:
		fs::path _root;
		bool _mountedEngine = false;
	};

} // namespace

TEST_F(WebFrameTest, SyncFrameWaitsOneRefresh) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	const f32 hz = WaitForRefresh();
	ASSERT_GT(hz, 0.0f);
	for (int frame = 0; frame < 5; ++frame) {
		Frame(Color::Black());
	}
	constexpr int FRAMES = 60;
	u32 synced = 0;
	const auto start = std::chrono::steady_clock::now();
	for (int frame = 0; frame < FRAMES; ++frame) {
		const RHI::FrameSync sync = Frame(Color::Black());
		EXPECT_EQ(sync.waitable, 1u);
		synced += sync.synced;
	}
	const f64 mean = SecondsSince(start) / FRAMES;
	const f64 refresh = 1.0 / static_cast<f64>(hz);
	EXPECT_EQ(synced, static_cast<u32>(FRAMES));
	EXPECT_NEAR(mean, refresh, refresh * 0.2) << "mean frame " << mean * 1000.0 << " ms at " << hz << " Hz";
}

TEST_F(WebFrameTest, SyncFrameReturnsWithoutAFrame) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	Frame(Color::Black());
	ShalltearTestsHoldFrames(1);
	const auto start = std::chrono::steady_clock::now();
	const RHI::FrameSync sync = Frame(Color::Black());
	const f64 waited = SecondsSince(start);
	ShalltearTestsHoldFrames(0);
	EXPECT_EQ(sync.waitable, 1u);
	EXPECT_EQ(sync.synced, 0u);
	EXPECT_GE(waited, 0.09);
	EXPECT_LT(waited, 0.5);
	EXPECT_EQ(Frame(Color::Black()).synced, 1u);
}

TEST_F(WebFrameTest, HiddenRecordStopsFrames) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	const u32 visibility = static_cast<u32>(Web::RecordKind::Visibility);
	FramePacer pacer(true);
	std::vector<f64> frames;
	const auto start = std::chrono::steady_clock::now();
	ShalltearTestsPostRecord(visibility, 0, 0);
	ShalltearTestsPostLater(visibility, 1, 300);
	while (SecondsSince(start) < 1.0) {
		if (pacer.BeginFrame()) {
			Frame(Color::Black());
			frames.push_back(SecondsSince(start));
		}
	}
	ASSERT_GE(frames.size(), 2u);
	f64 longest = 0.0;
	size_t resumed = 0;
	for (size_t i = 1; i < frames.size(); ++i) {
		if (frames[i] - frames[i - 1] > longest) {
			longest = frames[i] - frames[i - 1];
			resumed = i;
		}
	}
	EXPECT_GE(longest, 0.28);
	EXPECT_LT(longest, 0.6);
	EXPECT_LT(frames[resumed - 1], 0.1);
	EXPECT_GE(frames.size() - resumed, 10u);
	EXPECT_FALSE(WindowInternal::GetState().suspended);
}

TEST_F(WebFrameTest, SimulatedLossRecoversOnTheCanvas) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	std::vector<u8> pixels;
	ASSERT_EQ(Frame(Color::Red(), &pixels).waitable, 1u);
	Texel center = CenterOf(pixels);
	EXPECT_GT(center.r, 250);
	EXPECT_LT(center.g, 5);

	_device->SimulateLoss();
	EXPECT_TRUE(_device->IsLost());
	EXPECT_EQ(Frame(Color::Green()).waitable, 0u);
	ASSERT_TRUE(_device->Recover());
	EXPECT_FALSE(_device->IsLost());

	ASSERT_EQ(Frame(Color::Green(), &pixels).waitable, 1u);
	center = CenterOf(pixels);
	EXPECT_LT(center.r, 5);
	EXPECT_GT(center.g, 250);
	EXPECT_EQ(_chain->GetSize(), _window->GetClientSize());
	EXPECT_EQ(_log.Delivered().Count("device rebuilt"), 1u) << _log.Delivered().Joined();
}

TEST_F(WebFrameTest, WaitAfterAcquireKeepsTheFrame) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	RHI::CommandList& cmd = *_device->BeginFrame();
	const RHI::TextureHandle image = _chain->AcquireNextImage();
	ASSERT_TRUE(image.IsValid());
	_device->WaitIdle();
	cmd.TransitionTexture(image, RHI::ResourceState::RenderTarget);
	RHI::RenderPassDesc::Attachment color;
	color.texture = image;
	color.clearColor = Color::Blue();
	RHI::RenderPassDesc pass;
	pass.colorAttachments = {&color, 1};
	cmd.BeginRenderPass(pass);
	cmd.EndRenderPass();
	_device->EndFrame();
	_chain->Present();
	RHI::SwapChain* presented[] = {_chain};
	EXPECT_EQ(RHI::SyncFrame(presented, 1.0 / 60.0, 0).waitable, 1u);
	_device->WaitIdle();
	EXPECT_EQ(_log.Delivered().Count("validation error"), 0u) << _log.Delivered().Joined();
}

TEST_F(WebFrameTest, PresentedFrameSubmitsOnce) {
	if (!MakeChain()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	Frame(Color::Black());
	ShalltearTestsCountSubmits();
	ASSERT_EQ(Frame(Color::Red()).synced, 1u);
	EXPECT_EQ(ShalltearTestsCountSubmits(), 1);
	EXPECT_EQ(_log.Delivered().Count("validation error"), 0u) << _log.Delivered().Joined();
}

TEST_F(WebFrameTest, LitSceneReachesTheCanvas) {
	RenderStack stack;
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no WebGPU adapter in this browser";
	}
	Asset* meshAsset = AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)));
	ASSERT_NE(meshAsset, nullptr);
	MeshAsset* mesh = static_cast<MeshAsset*>(meshAsset);
	ASSERT_FALSE(mesh->defaultMaterials.empty());
	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(mesh->defaultMaterials[0]);
	ASSERT_NE(materialAsset, nullptr);

	Handle<Scene> scene = SceneSystem::CreateScene("LitCanvas");
	Handle<SceneObject> cameraObject = SceneSystem::CreateObject("Camera", scene);
	cameraObject->SetLocalPosition(Vec3(0.0f, 0.0f, -2.0f));
	Handle<Camera> camera = cameraObject->AddComponent<Camera>();
	camera->SetTargetWindow(_window);
	camera->SetBackgroundType(BackgroundType::SolidColor);
	camera->SetClearColor(Color(0.0f, 0.0f, 0.25f));
	Handle<Light> light = SceneSystem::CreateObject("Sun", scene)->AddComponent<Light>();
	light->SetIntensity(2.0f);
	Handle<MeshRenderer> renderer = SceneSystem::CreateObject("Cube", scene)->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(mesh));
	renderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(materialAsset)));

	for (int frame = 0; frame < 30; ++frame) {
		RenderStack::Frame();
	}
	const GraphicsInternal::PresentCounts presents = GraphicsInternal::GetLastFramePresents();
	EXPECT_EQ(presents.windows, 1u);
	EXPECT_EQ(presents.vsyncWindows, 1u);
	EXPECT_EQ(presents.displaySynced, 1u);
	FramePacingInternal::PacingInputs inputs;
	inputs.windowsPresented = presents.windows;
	inputs.vsyncWindowsPresented = presents.vsyncWindows;
	inputs.refreshRate = _window->GetMonitor().refreshRate;
	EXPECT_EQ(FramePacingInternal::ResolvePacing(inputs).intervalSeconds, 0.0);

	bool delivered = false;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	GraphicsInternal::RequestNativeWindowCapture(_window, [&](bool ok, Vector<u8>&& rgba8, Vec2I at) -> GraphicsInternal::CaptureFollowUp {
		delivered = ok;
		pixels = std::move(rgba8);
		size = at;
		return {};
	});
	for (int frame = 0; frame < 10 && !delivered; ++frame) {
		RenderStack::Frame();
	}
	ASSERT_TRUE(delivered);
	ASSERT_EQ(size, _window->GetClientSize());
	Vector<u8> png{GetMemoryResource(MemTag::Graphics)};
	if (ImageEncoding::EncodePNG({pixels.data(), pixels.size()}, size, png)) {
		ShalltearTestsSaveFile("LitSceneReachesTheCanvas.png", png.data(), static_cast<i32>(png.size()));
	}
	auto texel = [&](i32 x, i32 y) {
		const size_t at = (static_cast<size_t>(y) * size.x + x) * 4;
		return Texel{pixels[at], pixels[at + 1], pixels[at + 2]};
	};
	const Texel lit = texel(size.x / 2, size.y / 2);
	const Texel inside = texel(size.x / 2, size.y / 2 + size.y / 10);
	const Texel outside = texel(size.x / 2, size.y - size.y / 10);
	EXPECT_GT(lit.r, 150);
	EXPECT_NEAR(lit.g, lit.r, 3);
	EXPECT_NEAR(lit.b, lit.r, 3);
	EXPECT_NEAR(inside.r, lit.r, 3);
	EXPECT_NEAR(inside.g, lit.g, 3);
	EXPECT_NEAR(inside.b, lit.b, 3);
	EXPECT_LT(outside.r + outside.g, 8);
	EXPECT_GT(outside.b, 40);

	SceneSystem::UnloadScene(scene);
	RenderStack::Frame();
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(meshAsset);
}
