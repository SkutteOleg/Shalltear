#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#include <filesystem>

using namespace Shalltear;

namespace {

	std::filesystem::path FindRepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	void MoveTo(UI::Context& context, UI::ElementHandle box, f32 left) {
		UI::Style style = context.GetStyle(box);
		style.left = UI::Length::Pixel(left);
		context.SetStyle(box, style);
	}

	class LateLabelMover : public Behavior {
	public:
		UI::Context* context = nullptr;
		UI::ElementHandle label;
		f32 left = 0.0f;

		SLT_REFLECT_COMPONENT(LateLabelMover, Behavior)
		SLT_END_REFLECT()
	protected:
		void OnLateUpdate() override {
			if (context) {
				MoveTo(*context, label, left);
			}
		}
	};

	SLT_REGISTER_TYPE(LateLabelMover)

	struct StageWrite {
		UI::Context* context = nullptr;
		UI::ElementHandle box;
		f32 left = 0.0f;
	};

	void WriteFromStage(const FrameStageArgs&, void* user) {
		auto* write = static_cast<StageWrite*>(user);
		MoveTo(*write->context, write->box, write->left);
	}

	struct RGBA {
		u8 r = 0, g = 0, b = 0, a = 0;
		bool operator==(const RGBA&) const = default;
	};

	RGBA TexelAt(const Vector<u8>& pixels, Vec2I size, i32 x, i32 y) {
		size_t index = (static_cast<size_t>(y) * size.x + x) * 4;
		return {pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
	}

	InputEvent MouseAt(InputEventType type, i32 x, i32 y) {
		InputEvent event{};
		event.type = type;
		event.button = MouseButton::Left;
		event.mousePosPx = {x, y};
		return event;
	}

	const u8 _STAGE_OWNER = 0;

	class UIFrameSettleFixture : public ::testing::Test {
	protected:
		bool _mounted = false;

		void SetUp() override {
			std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			UISystem::Initialize();
			SceneSystem::Initialize();
		}

		void TearDown() override {
			FrameStages::UnregisterOwnedBy(&_STAGE_OWNER);
			SceneSystem::Terminate();
			UISystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
		}

		static void Run(FrameStage stage) {
			FrameStages::Run(stage, FrameStageArgs{});
		}

		static void RunAfterUIUpdate() {
			Run(FrameStage::LateUpdate);
			Run(FrameStage::EndFrame);
			Run(FrameStage::Render);
		}

		static UI::ElementHandle PlaceBox(UI::Context& context, f32 left, Color color) {
			UI::ElementHandle box = context.CreateElement();
			context.AppendChild(context.GetRoot(), box);
			UI::Style style;
			style.position = UI::Position::Absolute;
			style.left = UI::Length::Pixel(left);
			style.top = UI::Length::Pixel(0.0f);
			style.width = UI::Length::Pixel(8.0f);
			style.height = UI::Length::Pixel(8.0f);
			style.background = UI::Brush::SolidColor(color);
			context.SetStyle(box, style);
			return box;
		}

		static Handle<Window> MakeHiddenWindow() {
			WindowDesc desc;
			desc.title = "UIFrameSettleTest";
			desc.clientSize = {120, 40};
			desc.flags = WindowFlags::Hidden;
			return WindowSystem::Create(desc);
		}
	};

} // anonymous namespace

TEST_F(UIFrameSettleFixture, LateUpdateMoveLaysOutBeforeRender) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle label = PlaceBox(*context, 0.0f, Color::Red());

	Handle<Scene> scene = SceneSystem::CreateScene("ui-frame-settle");
	ASSERT_TRUE(scene.IsValid());
	Handle<SceneObject> object = SceneSystem::CreateObject("mover", scene);
	ASSERT_TRUE(object.IsValid());
	LateLabelMover* mover = object->AddComponent<LateLabelMover>().Get();
	ASSERT_NE(mover, nullptr);
	mover->context = context;
	mover->label = label;
	mover->left = 40.0f;

	Run(FrameStage::Update);
	Run(FrameStage::UIUpdate);
	EXPECT_FLOAT_EQ(context->GetLayout(label).borderBox.x, 0.0f);
	RunAfterUIUpdate();
	EXPECT_FLOAT_EQ(context->GetLayout(label).borderBox.x, 40.0f);

	mover->left = 60.0f;
	Run(FrameStage::Update);
	Run(FrameStage::UIUpdate);
	EXPECT_FLOAT_EQ(context->GetLayout(label).borderBox.x, 40.0f);
	RunAfterUIUpdate();
	EXPECT_FLOAT_EQ(context->GetLayout(label).borderBox.x, 60.0f);

	mover->context = nullptr;
	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, ElementShownLateLaysOutBeforeRender) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle box = PlaceBox(*context, 30.0f, Color::Red());
	context->SetVisible(box, false);

	Run(FrameStage::UIUpdate);
	const UI::Rect hidden = context->GetLayout(box).borderBox;
	EXPECT_FALSE(hidden.x == 30.0f && hidden.w == 8.0f && hidden.h == 8.0f);
	context->SetVisible(box, true);
	RunAfterUIUpdate();
	const UI::Rect shown = context->GetLayout(box).borderBox;
	EXPECT_FLOAT_EQ(shown.x, 30.0f);
	EXPECT_FLOAT_EQ(shown.w, 8.0f);
	EXPECT_FLOAT_EQ(shown.h, 8.0f);

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, LateTextGrowsBoxBeforeRender) {
	Handle<FontAsset> font = UISystem::GetDefaultFont();
	if (!font.IsValid()) {
		GTEST_SKIP() << "default font unavailable";
	}
	UISurfaceId surface = UISystem::CreateSurface({400, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle label = context->CreateElement();
	context->AppendChild(context->GetRoot(), label);
	UI::Style style;
	style.position = UI::Position::Absolute;
	context->SetStyle(label, style);
	context->SetText(label, font, 16.0f, Color::White(), "1");

	Run(FrameStage::UIUpdate);
	const f32 shortWidth = context->GetLayout(label).borderBox.w;
	ASSERT_GT(shortWidth, 0.0f);
	context->SetText(label, font, 16.0f, Color::White(), "1000000");
	RunAfterUIUpdate();
	const f32 longWidth = context->GetLayout(label).borderBox.w;
	EXPECT_GT(longWidth, shortWidth * 3.0f);

	Run(FrameStage::UIUpdate);
	EXPECT_FLOAT_EQ(context->GetLayout(label).borderBox.w, longWidth);

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, EndFrameWriteLaysOutBeforeRender) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle box = PlaceBox(*context, 0.0f, Color::Red());

	StageWrite write{context, box, 50.0f};
	ASSERT_TRUE(FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Late, &WriteFromStage, &write, &_STAGE_OWNER));

	Run(FrameStage::UIUpdate);
	EXPECT_FLOAT_EQ(context->GetLayout(box).borderBox.x, 0.0f);
	RunAfterUIUpdate();
	EXPECT_FLOAT_EQ(context->GetLayout(box).borderBox.x, 50.0f);

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, LaterSurfaceClickSettlesEarlierSurface) {
	UISurfaceId first = UISystem::CreateSurface({100, 40});
	UISurfaceId second = UISystem::CreateSurface({100, 40});
	ASSERT_NE(first, INVALID_UI_SURFACE);
	ASSERT_NE(second, INVALID_UI_SURFACE);
	UI::Context* target = UISystem::GetSurfaceContext(first);
	UI::Context* clicked = UISystem::GetSurfaceContext(second);
	ASSERT_NE(target, nullptr);
	ASSERT_NE(clicked, nullptr);
	UI::ElementHandle moved = PlaceBox(*target, 0.0f, Color::Red());
	UI::ElementHandle button = PlaceBox(*clicked, 0.0f, Color::Blue());
	int clicks = 0;
	clicked->Events(button).onClick = [&] {
		++clicks;
		MoveTo(*target, moved, 70.0f);
	};
	Run(FrameStage::UIUpdate);

	clicked->InjectInput(MouseAt(InputEventType::MouseMove, 4, 4));
	clicked->InjectInput(MouseAt(InputEventType::MouseDown, 4, 4));
	clicked->InjectInput(MouseAt(InputEventType::MouseUp, 4, 4));
	Run(FrameStage::UIUpdate);
	ASSERT_EQ(clicks, 1);
	EXPECT_FLOAT_EQ(target->GetLayout(moved).borderBox.x, 0.0f);
	RunAfterUIUpdate();
	EXPECT_FLOAT_EQ(target->GetLayout(moved).borderBox.x, 70.0f);

	UISystem::DestroySurface(second);
	UISystem::DestroySurface(first);
}

TEST_F(UIFrameSettleFixture, WindowContextsSettleBeforeRender) {
	if (!TestPlatform::HasDisplay()) {
		GTEST_SKIP() << "no display in this process";
	}
	if (!TestPlatform::OpensMoreWindows()) {
		GTEST_SKIP() << "this platform has 1 window";
	}
	Handle<Window> left = MakeHiddenWindow();
	Handle<Window> right = MakeHiddenWindow();
	ASSERT_TRUE(left.IsValid());
	ASSERT_TRUE(right.IsValid());
	UI::Context* leftContext = UISystem::CreateContext(left);
	UI::Context* rightContext = UISystem::CreateContext(right);
	ASSERT_NE(leftContext, nullptr);
	ASSERT_NE(rightContext, nullptr);
	UI::ElementHandle leftBox = PlaceBox(*leftContext, 0.0f, Color::Red());
	UI::ElementHandle rightBox = PlaceBox(*rightContext, 0.0f, Color::Red());

	Run(FrameStage::UIUpdate);
	const f32 scale = leftContext->GetContentScale();
	ASSERT_GT(scale, 0.0f);
	EXPECT_FLOAT_EQ(leftContext->GetLayout(leftBox).borderBox.x, 0.0f);
	MoveTo(*leftContext, leftBox, 20.0f);
	MoveTo(*rightContext, rightBox, 30.0f);
	RunAfterUIUpdate();
	EXPECT_FLOAT_EQ(leftContext->GetLayout(leftBox).borderBox.x, 20.0f * scale);
	EXPECT_FLOAT_EQ(rightContext->GetLayout(rightBox).borderBox.x, 30.0f * rightContext->GetContentScale());

	UISystem::DestroyContext(right);
	UISystem::DestroyContext(left);
}

TEST_F(UIFrameSettleFixture, QuietFrameLaysOutNothingBeforeRender) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle box = PlaceBox(*context, 0.0f, Color::Red());
	Run(FrameStage::UIUpdate);

	context->ResetLayoutStats();
	RunAfterUIUpdate();
	EXPECT_EQ(context->GetLayoutStats().passes, 0u);

	Run(FrameStage::UIUpdate);
	MoveTo(*context, box, 10.0f);
	context->ResetLayoutStats();
	RunAfterUIUpdate();
	EXPECT_EQ(context->GetLayoutStats().passes, 1u);
	EXPECT_FLOAT_EQ(context->GetLayout(box).borderBox.x, 10.0f);

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, LateMoveUnderPointerTakesHover) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle box = PlaceBox(*context, 0.0f, Color::Red());
	context->SetHoverable(box, true);
	context->InjectInput(MouseAt(InputEventType::MouseMove, 54, 4));
	Run(FrameStage::UIUpdate);
	EXPECT_NE(context->GetHovered(), box);

	MoveTo(*context, box, 50.0f);
	RunAfterUIUpdate();
	EXPECT_EQ(context->GetHovered(), box);

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, RenderPassRoutesNoInput) {
	UISurfaceId surface = UISystem::CreateSurface({100, 40});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle button = PlaceBox(*context, 0.0f, Color::Blue());
	UI::ElementHandle doomed = PlaceBox(*context, 20.0f, Color::Red());
	int clicks = 0;
	context->Events(button).onClick = [&] { ++clicks; };
	Run(FrameStage::UIUpdate);

	context->InjectInput(MouseAt(InputEventType::MouseMove, 4, 4));
	context->InjectInput(MouseAt(InputEventType::MouseDown, 4, 4));
	context->InjectInput(MouseAt(InputEventType::MouseUp, 4, 4));
	context->DestroyElementNextUpdate(doomed);
	RunAfterUIUpdate();
	EXPECT_EQ(clicks, 0);
	EXPECT_TRUE(context->IsAlive(doomed));

	Run(FrameStage::UIUpdate);
	EXPECT_EQ(clicks, 1);
	EXPECT_FALSE(context->IsAlive(doomed));

	UISystem::DestroySurface(surface);
}

TEST_F(UIFrameSettleFixture, LateMoveReachesPixelsSameFrame) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	UISurfaceId surface = UISystem::CreateSurface({64, 16});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::ElementHandle box = PlaceBox(*context, 0.0f, Color::Red());

	Run(FrameStage::UIUpdate);
	MoveTo(*context, box, 40.0f);
	RunAfterUIUpdate();

	RHI::TextureHandle texture = UISystem::GetSurfaceTexture(surface);
	RHI::Device* device = RenderSystem::GetDevice();
	ASSERT_TRUE(texture.IsValid());
	ASSERT_NE(device, nullptr);
	const Vec2I size = context->GetSize();
	ASSERT_EQ(size, (Vec2I{64, 16}));
	Vector<u8> pixels{GetMemoryResource(MemTag::Debug)};
	pixels.resize(static_cast<size_t>(size.x) * size.y * 4);
	device->ReadbackTexture(texture, {pixels.data(), pixels.size()});
	EXPECT_EQ(TexelAt(pixels, size, 44, 4), (RGBA{255, 0, 0, 255}));
	EXPECT_EQ(TexelAt(pixels, size, 4, 4), (RGBA{0, 0, 0, 0}));

	UISystem::DestroySurface(surface);
}
