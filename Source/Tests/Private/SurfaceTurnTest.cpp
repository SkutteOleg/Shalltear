#include "TestsPCH.h"

#include "Checkout.h"
#include "TestPlatform.h"

#include "Graphics/PresentPolicy.h"
#include "Graphics/SurfaceTurn.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window.h"

#if !defined(SHALLTEAR_SHARED)
#include "Graphics/FrameCapture.h"
#endif

#include <atomic>
#include <chrono>
#include <filesystem>

using namespace Shalltear;
using RHI::SurfaceRotation;

namespace {

	namespace fs = std::filesystem;

	constexpr SurfaceRotation TURNS[] = {SurfaceRotation::Rotate90, SurfaceRotation::Rotate180, SurfaceRotation::Rotate270};

	constexpr Color Red{1.0f, 0.0f, 0.0f, 1.0f};
	constexpr Color Blue{0.0f, 0.0f, 1.0f, 1.0f};
	constexpr Color Green{0.0f, 1.0f, 0.0f, 1.0f};
	constexpr Color White{1.0f, 1.0f, 1.0f, 1.0f};

	class SurfaceFixture : public ::testing::Test {
	protected:
		fs::path _root;
		bool _mountedEngine = false;
		Handle<Scene> _scene;
		Handle<Window> _window;

		void SetUp() override {
			if (!TestPlatform::HasDisplay()) {
				GTEST_SKIP() << "no display on this platform";
			}
			static std::atomic<u64> counter{0};
			_root = fs::temp_directory_path() / ("shalltear_surface_" + std::to_string(counter.fetch_add(1)) + "_" +
												 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
			_scene = SceneSystem::CreateScene("Surface");
			if (!RenderSystem::IsRenderingAvailable()) {
				return;
			}
			WindowDesc desc;
			desc.title = "SurfaceTurnTest";
			desc.clientSize = {96, 64};
			desc.flags = WindowFlags::Hidden;
			_window = WindowSystem::Create(desc);
		}

		void TearDown() override {
			if (_root.empty()) {
				return;
			}
			if (UISystem::IsInitialized()) {
				UISystem::Terminate();
			}
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mountedEngine) {
				FileSystem::Unmount("engine");
			}
			FileSystem::Unmount("project");
			Settings::Terminate();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		void AddCamera(const char* name, const Color& clear, const RectF& rect) {
			Handle<Camera> camera = SceneSystem::CreateObject(name, _scene)->AddComponent<Camera>();
			camera->SetClearColor(clear);
			camera->SetBackgroundType(BackgroundType::SolidColor);
			camera->SetViewportRect(rect);
		}

		void AddQuadrants() {
			AddCamera("TopLeft", Red, RectF(0.0f, 0.0f, 0.5f, 0.5f));
			AddCamera("TopRight", Blue, RectF(0.5f, 0.0f, 0.5f, 0.5f));
			AddCamera("BottomLeft", Green, RectF(0.0f, 0.5f, 0.5f, 0.5f));
			AddCamera("BottomRight", White, RectF(0.5f, 0.5f, 0.5f, 0.5f));
		}

		static void Frame() {
			WindowSystem::PumpEvents();
			SceneSystem::UpdateAll();
			FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
			if (UISystem::IsInitialized()) {
				UISystem::Update();
			}
			RenderSystem::RenderAll();
		}

		void LoseSurface() const {
			WindowEvents::SurfaceChanged.Publish(EventBus::GetGlobal(), WindowSurfaceEvent{_window, false});
		}
	};

	class SurfaceEventTest : public SurfaceFixture {};

#if !defined(SHALLTEAR_SHARED)
	class PresentRotationTest : public SurfaceFixture {
	protected:
		struct Shot {
			bool delivered = false;
			bool captured = false;
			Vector<u8> rgba{GetMemoryResource(MemTag::Graphics)};
			Vec2I size{};
		};

		static GraphicsInternal::CaptureDelivery Into(Shot& shot) {
			return [&shot](bool ok, Vector<u8>&& rgba8, Vec2I at) -> GraphicsInternal::CaptureFollowUp {
				shot.delivered = true;
				shot.captured = ok;
				shot.rgba = std::move(rgba8);
				shot.size = at;
				return {};
			};
		}

		void Turn(SurfaceRotation rotation) {
			Frame();
			GraphicsInternal::SimulateWindowRotation(_window, rotation);
			Frame();
		}

		void CaptureBoth(Shot& upright, Shot& native) {
			GraphicsInternal::RequestWindowCapture(_window, Into(upright));
			GraphicsInternal::RequestNativeWindowCapture(_window, Into(native));
			for (int frame = 0; frame < 10 && !(upright.delivered && native.delivered); ++frame) {
				Frame();
			}
		}

		static u32 Texel(const Shot& shot, Vec2I at) {
			const size_t index = (static_cast<size_t>(at.y) * static_cast<size_t>(shot.size.x) + static_cast<size_t>(at.x)) * 4;
			return static_cast<u32>(shot.rgba[index]) | static_cast<u32>(shot.rgba[index + 1]) << 8 |
				   static_cast<u32>(shot.rgba[index + 2]) << 16;
		}

		static i32 Mismatches(const Shot& upright, const Shot& native, SurfaceRotation rotation) {
			i32 count = 0;
			for (i32 y = 0; y < upright.size.y; ++y) {
				for (i32 x = 0; x < upright.size.x; ++x) {
					const Vec2I turned = GraphicsInternal::TurnPoint({x, y}, upright.size, rotation);
					count += Texel(upright, {x, y}) != Texel(native, turned) ? 1 : 0;
				}
			}
			return count;
		}
	};
#endif

} // anonymous namespace

TEST(SurfaceTurnTest, PointsStayInsideTheTurnedRect) {
	const Vec2I upright{12, 7};
	const RectI rect{2, 1, 5, 3};
	for (SurfaceRotation rotation : TURNS) {
		const Vec2I size = GraphicsInternal::TurnSize(upright, rotation);
		const RectI turned = GraphicsInternal::TurnRect(rect, upright, rotation);
		EXPECT_EQ(turned.size.x * turned.size.y, rect.size.x * rect.size.y);
		for (const Vec2I corner : {Vec2I{2, 1}, Vec2I{6, 1}, Vec2I{2, 3}, Vec2I{6, 3}}) {
			const Vec2I point = GraphicsInternal::TurnPoint(corner, upright, rotation);
			EXPECT_GE(point.x, turned.position.x);
			EXPECT_LT(point.x, turned.position.x + turned.size.x);
			EXPECT_GE(point.y, turned.position.y);
			EXPECT_LT(point.y, turned.position.y + turned.size.y);
			EXPECT_LT(point.x, size.x);
			EXPECT_LT(point.y, size.y);
		}
	}
	EXPECT_EQ(GraphicsInternal::TurnPoint({0, 0}, upright, SurfaceRotation::Rotate90), Vec2I(6, 0));
	EXPECT_EQ(GraphicsInternal::TurnPoint({0, 0}, upright, SurfaceRotation::Rotate270), Vec2I(0, 11));
	EXPECT_EQ(GraphicsInternal::TurnRect(rect, upright, SurfaceRotation::None), rect);
}

TEST_F(SurfaceEventTest, RendererDropsTheSwapChain) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	Frame();
	ASSERT_TRUE(GraphicsInternal::HasWindowSwapChain(_window));
	LoseSurface();
	EXPECT_FALSE(GraphicsInternal::HasWindowSwapChain(_window));
}

TEST_F(SurfaceEventTest, NextPresentCreatesOne) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	Frame();
	LoseSurface();
	ASSERT_FALSE(GraphicsInternal::HasWindowSwapChain(_window));
	WindowEvents::SurfaceChanged.Publish(EventBus::GetGlobal(), WindowSurfaceEvent{_window, true});
	Frame();
	EXPECT_TRUE(GraphicsInternal::HasWindowSwapChain(_window));
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

TEST_F(SurfaceEventTest, LossDuringAFrameIsSafe) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	for (int frame = 0; frame < 3; ++frame) {
		Frame();
	}
	LoseSurface();
	LoseSurface();
	for (int frame = 0; frame < 3; ++frame) {
		Frame();
	}
	EXPECT_TRUE(GraphicsInternal::HasWindowSwapChain(_window));
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
	EXPECT_TRUE(RenderSystem::IsRenderingAvailable());
}

#if !defined(SHALLTEAR_SHARED)

TEST_F(PresentRotationTest, RotatedFrameMatchesUpright) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	for (SurfaceRotation rotation : TURNS) {
		Turn(rotation);
		Shot upright;
		Shot native;
		CaptureBoth(upright, native);
		ASSERT_TRUE(upright.captured && native.captured);
		EXPECT_EQ(native.size, GraphicsInternal::TurnSize(upright.size, rotation));
		EXPECT_EQ(Mismatches(upright, native, rotation), 0) << "rotation " << static_cast<int>(rotation);
	}
}

TEST_F(PresentRotationTest, OverlayTurnsWithTheScene) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddCamera("Scene", Blue, RectF(0.0f, 0.0f, 1.0f, 1.0f));
	UISystem::Initialize();
	UI::Context* context = UISystem::CreateContext(_window);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle corner = context->CreateElement();
	context->AppendChild(context->GetRoot(), corner);
	UI::Style style;
	style.width = UI::Length::Pixel(16.0f);
	style.height = UI::Length::Pixel(16.0f);
	style.background = UI::Brush::SolidColor(Red);
	context->SetStyle(corner, style);
	Turn(SurfaceRotation::Rotate90);
	Shot upright;
	Shot native;
	CaptureBoth(upright, native);
	ASSERT_TRUE(upright.captured && native.captured);
	if (UISystem::GetStats().drawCalls == 0) {
		GTEST_SKIP() << "engine://Shaders/UI.hlsl unavailable (dxcompiler not staged)";
	}
	const u32 red = 0xFFu;
	EXPECT_EQ(Texel(upright, {4, 4}), red);
	EXPECT_NE(Texel(upright, {upright.size.x - 4, upright.size.y - 4}), red);
	EXPECT_EQ(Texel(native, GraphicsInternal::TurnPoint({4, 4}, upright.size, SurfaceRotation::Rotate90)), red);
	EXPECT_EQ(Mismatches(upright, native, SurfaceRotation::Rotate90), 0);
	UISystem::DestroyContext(_window);
}

TEST_F(PresentRotationTest, RenderSizeAndRotationCompose) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	Turn(SurfaceRotation::Rotate90);
	WindowInternal::SetRenderSize(*_window.Get(), {32, 32});
	Frame();
	Shot upright;
	Shot native;
	CaptureBoth(upright, native);
	ASSERT_TRUE(upright.captured && native.captured);
	const Vec2I client = _window->GetClientSize();
	const Vec2I turned = GraphicsInternal::TurnSize(client, SurfaceRotation::Rotate90);
	EXPECT_EQ(upright.size, Vec2I(32, 32));
	EXPECT_EQ(native.size, client);
	const RectI shown = GraphicsInternal::TurnRect(WindowInternal::LetterboxRect(turned, {32, 32}), turned, SurfaceRotation::Rotate90);
	EXPECT_EQ(Texel(native, {0, 0}), 0u);
	EXPECT_NE(Texel(native, {shown.position.x + shown.size.x / 2, shown.position.y + shown.size.y / 2}), 0u);
}

TEST_F(PresentRotationTest, CaptureIsUpright) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	Shot before;
	Shot unused;
	CaptureBoth(before, unused);
	Turn(SurfaceRotation::Rotate180);
	Shot after;
	Shot native;
	CaptureBoth(after, native);
	ASSERT_TRUE(before.captured && after.captured);
	ASSERT_EQ(before.size, after.size);
	EXPECT_EQ(Texel(before, {2, 2}), Texel(after, {2, 2}));
	EXPECT_EQ(Texel(before, {before.size.x - 3, before.size.y - 3}), Texel(after, {after.size.x - 3, after.size.y - 3}));
	EXPECT_NE(Texel(after, {2, 2}), Texel(native, {2, 2}));
}

TEST_F(PresentRotationTest, SuboptimalPresentRebuildsTheChain) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_window.IsValid());
	AddQuadrants();
	Turn(SurfaceRotation::Rotate270);
	Shot upright;
	Shot native;
	CaptureBoth(upright, native);
	ASSERT_TRUE(upright.captured && native.captured);
	const Vec2I client = _window->GetClientSize();
	EXPECT_EQ(upright.size, Vec2I(client.y, client.x));
	EXPECT_EQ(native.size, client);
	Turn(SurfaceRotation::None);
	Shot back;
	Shot same;
	CaptureBoth(back, same);
	ASSERT_TRUE(back.captured && same.captured);
	EXPECT_EQ(back.size, client);
	EXPECT_EQ(same.size, client);
	EXPECT_EQ(GraphicsInternal::GetLastFramePresents().windows, 1u);
}

#endif
