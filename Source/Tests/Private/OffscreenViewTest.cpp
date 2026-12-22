#include "TestsPCH.h"

#include "GraphicsFixtures.h"
#include "TestPlatform.h"

#include <algorithm>
#include <array>

#include "Graphics/CommandAudit.h"
#include "Graphics/GraphicsSettings.h"
#include "Graphics/RenderGraph.h"
#include "Graphics/ShadowCascades.h"
#include "Graphics/ShadowCasterCulling.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/ObjectShadow.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/SkinnedMeshRenderer.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Math/HalfFloat.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/ProjectOps.h"

#include <chrono>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>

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

	u32 UnbatchedDraws() {
		const GraphicsStats stats = RenderSystem::GetStats();
		return stats.drawCalls + stats.drawCallsSaved;
	}

	class OffscreenViewFixture : public ::testing::Test {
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
			SceneSystem::Initialize();
		}

		void TearDown() override {
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
		}
	};

	class MSAAViewFixture : public ::testing::Test {
	protected:
		bool _mounted = false;
		bool _projectMounted = false;
		std::filesystem::path _root;

		void InitializeAt(i32 samples, bool validated = false) {
			static std::atomic<u64> counter{0};
			u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_msaa_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");

			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			if (validated) {
				GraphicsSettings* graphics =
					Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
				ASSERT_NE(graphics, nullptr);
				graphics->validation = true;
			}

			std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			_projectMounted = true;
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();

			if (!RenderSystem::IsRenderingAvailable()) {
				return;
			}
			const Guid profileId =
				AssetDatabase::CreateAsset(Path("project://Assets/Msaa.slprofile"), StringHash("GraphicsProfile"));
			ASSERT_TRUE(profileId.IsValid());
			auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(profileId));
			ASSERT_NE(profile, nullptr);
			profile->msaa = samples;

			GraphicsSettings* settings =
				Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			ASSERT_NE(settings, nullptr);
			settings->qualityProfiles = profileId.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
			RenderSystem::RenderAll();
		}

		void TearDown() override {
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
			if (_projectMounted) {
				FileSystem::Unmount("project");
			}
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}
	};

	struct RGBA {
		u8 r = 0, g = 0, b = 0, a = 0;
		bool operator==(const RGBA&) const = default;
	};

	RGBA TexelAt(const Vector<u8>& pixels, Vec2I size, i32 x, i32 y) {
		size_t index = (static_cast<size_t>(y) * size.x + x) * 4;
		return {pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
	}

	RGBA BrightestTexel(const Vector<u8>& pixels, Vec2I size) {
		RGBA best;
		u32 bestSum = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				RGBA texel = TexelAt(pixels, size, x, y);
				u32 sum = static_cast<u32>(texel.r) + texel.g + texel.b;
				if (sum > bestSum) {
					bestSum = sum;
					best = texel;
				}
			}
		}
		return best;
	}

	u32 CountDistinct(const Vector<u8>& pixels) {
		HashSet<u32> distinct{GetMemoryResource(MemTag::Graphics)};
		const u32* words = reinterpret_cast<const u32*>(pixels.data());
		for (size_t i = 0, n = pixels.size() / 4; i < n; ++i) {
			distinct.insert(words[i]);
		}
		return static_cast<u32>(distinct.size());
	}

	Mat4 LookForwardView(Vec3 eye) {
		return Mat4::TRS(eye, Quat::Identity(), Vec3::One()).Inverse();
	}

} // anonymous namespace

TEST(OffscreenViewHeadlessTest, APIIsInertWithoutARenderer) {
	ASSERT_FALSE(RenderSystem::IsInitialized());
	EXPECT_EQ(RenderSystem::CreateViewTarget({64, 64}), INVALID_VIEW_TARGET);
	EXPECT_FALSE(RenderSystem::GetViewTargetTexture(1).IsValid());
	EXPECT_EQ(RenderSystem::GetViewTargetSize(1), Vec2I{});
	RenderSystem::ResizeViewTarget(1, {32, 32});
	RenderSystem::DestroyViewTarget(1);
	RenderSystem::SubmitView(1, ViewDesc{});
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	EXPECT_FALSE(RenderSystem::ReadbackViewTarget(1, pixels, size));
}

TEST_F(OffscreenViewFixture, TargetLifetimeAndSizing) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ViewTargetId a = RenderSystem::CreateViewTarget({128, 64});
	ViewTargetId b = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(a, INVALID_VIEW_TARGET);
	ASSERT_NE(b, INVALID_VIEW_TARGET);
	EXPECT_NE(a, b);
	EXPECT_EQ(RenderSystem::GetViewTargetSize(a), (Vec2I{128, 64}));
	EXPECT_TRUE(RenderSystem::GetViewTargetTexture(a).IsValid());

	RenderSystem::ResizeViewTarget(a, {96, 96});
	EXPECT_EQ(RenderSystem::GetViewTargetSize(a), (Vec2I{96, 96}));
	RHI::TextureHandle before = RenderSystem::GetViewTargetTexture(a);
	RenderSystem::ResizeViewTarget(a, {96, 96});
	EXPECT_EQ(RenderSystem::GetViewTargetTexture(a), before);

	RenderSystem::DestroyViewTarget(a);
	EXPECT_FALSE(RenderSystem::GetViewTargetTexture(a).IsValid());
	EXPECT_EQ(RenderSystem::GetViewTargetSize(a), Vec2I{});
	RenderSystem::DestroyViewTarget(a);
	EXPECT_TRUE(RenderSystem::GetViewTargetTexture(b).IsValid());
	RenderSystem::DestroyViewTarget(b);
}

TEST_F(OffscreenViewFixture, SceneCameraWindowToggleRoundTrips) {
	EXPECT_TRUE(RenderSystem::GetSceneCamerasRenderToWindows());
	RenderSystem::SetSceneCamerasRenderToWindows(false);
	EXPECT_FALSE(RenderSystem::GetSceneCamerasRenderToWindows());
	RenderSystem::SetSceneCamerasRenderToWindows(true);
	EXPECT_TRUE(RenderSystem::GetSceneCamerasRenderToWindows());
}

TEST_F(OffscreenViewFixture, ClearColorLandsInTheSampleableResult) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
	desc.clearColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	ASSERT_EQ(size, (Vec2I{64, 64}));
	RGBA corner = TexelAt(pixels, size, 1, 1);
	EXPECT_LE(corner.r, 4);
	EXPECT_LE(corner.g, 4);
	EXPECT_LE(corner.b, 4);
	EXPECT_EQ(corner.a, 255);
	EXPECT_EQ(CountDistinct(pixels), 1u);

	RenderSystem::DestroyViewTarget(target);
}

TEST_F(OffscreenViewFixture, DebugLinesChangePixelsAndLandUpright) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const DebugLine lines[] = {
		{Vec3(-2.0f, 1.0f, 0.0f), Vec3(2.0f, 1.0f, 0.0f), Color32(255, 0, 0, 255)},
	};

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
	desc.clearColor = Color::Black();
	desc.lines = {lines, 1};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	ASSERT_EQ(size, (Vec2I{64, 64}));
	EXPECT_GT(CountDistinct(pixels), 1u);

	i32 topRedRows = 0;
	i32 bottomRedRows = 0;
	for (i32 y = 0; y < size.y; ++y) {
		bool rowHasRed = false;
		for (i32 x = 0; x < size.x; ++x) {
			RGBA texel = TexelAt(pixels, size, x, y);
			if (texel.r > 100 && texel.g < 80 && texel.b < 80) {
				rowHasRed = true;
				break;
			}
		}
		if (rowHasRed) {
			(y < size.y / 2 ? topRedRows : bottomRedRows) += 1;
		}
	}
	EXPECT_GT(topRedRows, 0);
	EXPECT_EQ(bottomRedRows, 0);

	RenderSystem::DestroyViewTarget(target);
}

TEST_F(OffscreenViewFixture, OverlayLinesIgnoreDepth) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ViewTargetId target = RenderSystem::CreateViewTarget({48, 48});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const DebugLine overlay[] = {
		{Vec3(-2.0f, 0.0f, 0.0f), Vec3(2.0f, 0.0f, 0.0f), Color32(0, 255, 0, 255)},
	};
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
	desc.clearColor = Color::Black();
	desc.overlayLines = {overlay, 1};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	bool sawGreen = false;
	for (i32 x = 0; x < size.x && !sawGreen; ++x) {
		for (i32 y = 0; y < size.y; ++y) {
			RGBA texel = TexelAt(pixels, size, x, y);
			if (texel.g > 100 && texel.r < 80) {
				sawGreen = true;
				break;
			}
		}
	}
	EXPECT_TRUE(sawGreen);

	RenderSystem::DestroyViewTarget(target);
}

TEST_F(OffscreenViewFixture, ViewsRenderWithoutAnyWindow) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderSystem::SetSceneCamerasRenderToWindows(false);
	ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.clearColor = Color(1.0f, 1.0f, 1.0f, 1.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA texel = TexelAt(pixels, size, 16, 16);
	EXPECT_GT(texel.r, 200);
	EXPECT_GT(texel.g, 200);
	EXPECT_GT(texel.b, 200);

	RenderSystem::DestroyViewTarget(target);
	RenderSystem::SetSceneCamerasRenderToWindows(true);
}

TEST_F(OffscreenViewFixture, StaleSubmissionsDoNotAccumulate) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.clearColor = Color::Black();
	desc.clearColor = Color(1.0f, 0.0f, 0.0f, 1.0f);
	RenderSystem::SubmitView(target, desc);
	desc.clearColor = Color(0.0f, 0.0f, 1.0f, 1.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA texel = TexelAt(pixels, size, 16, 16);
	EXPECT_GT(texel.b, 200);
	EXPECT_LT(texel.r, 60);

	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	EXPECT_GT(TexelAt(pixels, size, 16, 16).b, 200);

	RenderSystem::DestroyViewTarget(target);
}

namespace {

	class ValidationErrorSink : public ILogSink {
	public:
		static constexpr std::string_view Sentinel = "offscreen-view-test-sentinel";

		void ReceiveLog(const LogEvent& event) override {
			if (event.level < LogLevel::Error) {
				return;
			}
			bool watched = event.category == "Vulkan" ||
						   (event.category == "Graphics" && event.message.find("not ShaderResource") != str::npos);
			if (!watched) {
				return;
			}
			std::lock_guard lock(_mutex);
			if (event.message.find(Sentinel) != str::npos) {
				_sentinelSeen = true;
				return;
			}
			++_errors;
			if (_first.empty()) {
				_first = event.message;
			}
		}
		void Flush() override {}

		bool SentinelSeen() const {
			std::lock_guard lock(_mutex);
			return _sentinelSeen;
		}
		u32 Errors() const {
			std::lock_guard lock(_mutex);
			return _errors;
		}
		str FirstMessage() const {
			std::lock_guard lock(_mutex);
			return _first;
		}
	private:
		mutable std::mutex _mutex;
		u32 _errors = 0;
		bool _sentinelSeen = false;
		str _first;
	};

	class ScopedValidationWatch {
	public:
		ScopedValidationWatch() : _sink(std::make_shared<ValidationErrorSink>()) {
			_ownsJobSystem = JobSystem::GetWorkerCount() == 0;
			if (_ownsJobSystem) {
				JobSystem::Initialize();
			}
			LogManager::Initialize({false, false});
			LogManager::SetGlobalLevel(LogLevel::Trace);
			LogManager::AddSink(_sink);
		}
		~ScopedValidationWatch() {
			LogManager::RemoveSink(_sink);
			LogManager::Terminate();
			if (_ownsJobSystem) {
				JobSystem::Terminate();
			}
		}

		bool Settle(f64 timeoutSeconds = 5.0) {
			SLT_LOG_ERROR("Vulkan", "{}", ValidationErrorSink::Sentinel);
			auto deadline = std::chrono::steady_clock::now() +
							std::chrono::duration<f64>(timeoutSeconds);
			while (std::chrono::steady_clock::now() < deadline) {
				if (_sink->SentinelSeen()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		}

		u32 Errors() const { return _sink->Errors(); }
		str FirstMessage() const { return _sink->FirstMessage(); }
	private:
		std::shared_ptr<ValidationErrorSink> _sink;
		bool _ownsJobSystem = false;
	};

	void SubmitAndRender(ViewTargetId target, Color clearColor) {
		ViewDesc desc;
		desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
		desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
		desc.clearColor = clearColor;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
	}

} // anonymous namespace

TEST_F(OffscreenViewFixture, ResizeKeepsInFlightTextures) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ScopedValidationWatch watch;

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	constexpr i32 STEPS = 6;
	for (i32 i = 0; i < STEPS; ++i) {
		SubmitAndRender(target, Color(0.0f, 0.0f, 1.0f, 1.0f));
		RenderSystem::ResizeViewTarget(target, {96 + (i + 1) * 8, 96 + (i + 1) * 8});
	}
	SubmitAndRender(target, Color(0.0f, 0.0f, 1.0f, 1.0f));

	ASSERT_TRUE(watch.Settle());
	EXPECT_EQ(watch.Errors(), 0u) << "validation complained: " << watch.FirstMessage();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	EXPECT_EQ(size.x, 96 + STEPS * 8);
	EXPECT_GT(TexelAt(pixels, size, size.x / 2, size.y / 2).b, 200);

	RenderSystem::DestroyViewTarget(target);
}

TEST_F(OffscreenViewFixture, DestroyKeepsInFlightTextures) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ScopedValidationWatch watch;

	for (i32 i = 0; i < 4; ++i) {
		ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
		ASSERT_NE(target, INVALID_VIEW_TARGET);
		SubmitAndRender(target, Color(1.0f, 0.0f, 0.0f, 1.0f));
		RenderSystem::DestroyViewTarget(target);
	}
	RenderSystem::RenderAll();
	RenderSystem::RenderAll();

	ASSERT_TRUE(watch.Settle());
	EXPECT_EQ(watch.Errors(), 0u) << "validation complained: " << watch.FirstMessage();
}

TEST_F(OffscreenViewFixture, ColdTargetBecomesSampleableWithNothingSubmitted) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RHI::Device* device = RenderSystem::GetDevice();
	ASSERT_NE(device, nullptr);

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	RHI::TextureHandle color = RenderSystem::GetViewTargetTexture(target);
	ASSERT_TRUE(color.IsValid());
	EXPECT_EQ(device->GetTextureState(color), RHI::ResourceState::Undefined);

	RenderSystem::RenderAll();
	EXPECT_EQ(device->GetTextureState(color), RHI::ResourceState::ShaderResource);

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	ASSERT_EQ(size, (Vec2I{64, 64}));
	EXPECT_EQ(CountDistinct(pixels), 1u);
	EXPECT_EQ(TexelAt(pixels, size, 7, 11), (RGBA{0, 0, 0, 255}));

	RenderSystem::ResizeViewTarget(target, {80, 48});
	RHI::TextureHandle resized = RenderSystem::GetViewTargetTexture(target);
	ASSERT_TRUE(resized.IsValid());
	EXPECT_EQ(device->GetTextureState(resized), RHI::ResourceState::Undefined);
	RenderSystem::RenderAll();
	EXPECT_EQ(device->GetTextureState(resized), RHI::ResourceState::ShaderResource);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	ASSERT_EQ(size, (Vec2I{80, 48}));
	EXPECT_EQ(CountDistinct(pixels), 1u);

	SubmitAndRender(target, Color(0.0f, 0.0f, 1.0f, 1.0f));
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	EXPECT_GT(TexelAt(pixels, size, size.x / 2, size.y / 2).b, 200);

	RenderSystem::DestroyViewTarget(target);
}

namespace {

	class ViewTargetSamplingFixture : public ::testing::Test {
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
		}

		void TearDown() override {
			UISystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
		}
	};

} // anonymous namespace

TEST_F(ViewTargetSamplingFixture, PaintingANeverSubmittedTargetIsClean) {
	if (!TestPlatform::HasDisplay()) {
		GTEST_SKIP() << "no display in this process";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ScopedValidationWatch watch;

	WindowDesc windowDesc;
	windowDesc.title = "ViewTargetSamplingTest";
	windowDesc.clientSize = {320, 240};
	windowDesc.flags = WindowFlags::Hidden;
	Handle<Window> window = WindowSystem::Create(windowDesc);
	ASSERT_TRUE(window.IsValid());
	UI::Context* ctx = UISystem::CreateContext(window);
	ASSERT_NE(ctx, nullptr);

	RenderSystem::SetSceneCamerasRenderToWindows(false);
	ViewTargetId target = RenderSystem::CreateViewTarget({160, 120});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	UI::ElementHandle host = ctx->CreateElement();
	ctx->AppendChild(ctx->GetRoot(), host);
	UI::Style style;
	style.width = UI::Length::Percent(1.0f);
	style.height = UI::Length::Percent(1.0f);
	ctx->SetStyle(host, style);
	ctx->Events(host).customDraw = [target](UI::Context& c, UI::ElementHandle element, UI::PaintScope& paint) {
		RHI::TextureHandle texture = RenderSystem::GetViewTargetTexture(target);
		if (!texture.IsValid()) {
			return;
		}
		paint.EmitTexturedQuad(c.GetLayout(element).content, texture, {0.0f, 0.0f, 1.0f, 1.0f},
							   Color::White(), UI::SamplerKind::LinearClamp);
	};

	for (int frame = 0; frame < 2; ++frame) {
		WindowSystem::PumpEvents();
		UISystem::Update();
		RenderSystem::RenderAll();
	}
	RenderSystem::ResizeViewTarget(target, {192, 96});
	for (int frame = 0; frame < 2; ++frame) {
		WindowSystem::PumpEvents();
		UISystem::Update();
		RenderSystem::RenderAll();
	}

	UISystem::Stats stats = UISystem::GetStats();
	ASSERT_GT(stats.quads, 0u);
	if (stats.drawCalls == 0) {
		GTEST_SKIP() << "engine://Shaders/UI.hlsl unavailable (dxcompiler not staged)";
	}

	ASSERT_TRUE(watch.Settle());
	EXPECT_EQ(watch.Errors(), 0u) << watch.FirstMessage();

	RenderSystem::DestroyViewTarget(target);
	RenderSystem::SetSceneCamerasRenderToWindows(true);
	WindowSystem::RequestDestroy(window);
	WindowSystem::PumpEvents();
}

TEST_F(OffscreenViewFixture, PresentPassEncodesLinearLightToSRGB) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderSystem::SetSceneCamerasRenderToWindows(false);
	ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.clearColor = Color(0.2140f, 0.2140f, 0.2140f, 1.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA texel = TexelAt(pixels, size, 16, 16);
	EXPECT_NEAR(texel.r, 128, 1);
	EXPECT_NEAR(texel.g, 128, 1);
	EXPECT_NEAR(texel.b, 128, 1);

	RenderSystem::DestroyViewTarget(target);
	RenderSystem::SetSceneCamerasRenderToWindows(true);
}

namespace {

	Handle<SceneObject> AddCube(Handle<Scene> scene, f32 x) {
		Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
		Asset* materialAsset = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
		if (!meshAsset || !materialAsset) {
			return {};
		}
		Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
		Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
		renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
		renderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(materialAsset)));
		object->SetLocalPosition(Vec3(x, 0.0f, 0.0f));
		return object;
	}

	void CountHalves(const Vector<u8>& pixels, Vec2I size, u32& outLeft, u32& outRight) {
		outLeft = 0;
		outRight = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				RGBA texel = TexelAt(pixels, size, x, y);
				if (texel.r > 24 || texel.g > 24 || texel.b > 24) {
					(x < size.x / 2 ? outLeft : outRight) += 1;
				}
			}
		}
	}

} // anonymous namespace

TEST_F(OffscreenViewFixture, ViewDrawsOnlyScenesItNames) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<Scene> stage = SceneSystem::CreateScene("Stage");
	if (!AddCube(level, -1.6f).IsValid() || !AddCube(stage, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
	desc.clearColor = Color::Black();

	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	Vector<u8> both{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, both, size));
	u32 bothLeft = 0;
	u32 bothRight = 0;
	CountHalves(both, size, bothLeft, bothRight);
	ASSERT_GT(bothLeft, 40u);
	ASSERT_GT(bothRight, 40u);

	const Handle<Scene> only[] = {stage};
	desc.scenes = {only, 1};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	Vector<u8> staged{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, staged, size));
	u32 stagedLeft = 0;
	u32 stagedRight = 0;
	CountHalves(staged, size, stagedLeft, stagedRight);
	EXPECT_EQ(stagedLeft, 0u) << stagedLeft << " pixels";
	EXPECT_NEAR(static_cast<f32>(stagedRight), static_cast<f32>(bothRight), 2.0f);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(stage);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, DeadFilterSceneDrawsAll) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddCube(level, 0.0f).IsValid()) {
		GTEST_SKIP();
	}
	Handle<Scene> doomed = SceneSystem::CreateScene("Doomed");
	SceneSystem::EndFrame();
	SceneSystem::UnloadScene(doomed);
	SceneSystem::EndFrame();
	ASSERT_FALSE(doomed.IsValid());

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Handle<Scene> only[] = {doomed};
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
	desc.clearColor = Color::Black();
	desc.scenes = {only, 1};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	u32 left = 0;
	u32 right = 0;
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left + right, 40u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

namespace {

	void AddSun(Handle<Scene> scene, f32 intensity = 3.0f) {
		Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
		sun->SetLocalRotation(Quat::FromEuler(Vec3(20.0f, 0.0f, 0.0f)));
		sun->AddComponent<Light>()->SetIntensity(intensity);
	}

	ViewDesc CubeView() {
		ViewDesc desc;
		desc.view = LookForwardView(Vec3(0.0f, 0.0f, -5.0f));
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
		desc.cameraPosition = Vec3(0.0f, 0.0f, -5.0f);
		desc.clearColor = Color::Black();
		return desc;
	}

	bool RenderAndRead(ViewTargetId target, const ViewDesc& desc, Vector<u8>& outPixels, Vec2I& outSize) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		return RenderSystem::ReadbackViewTarget(target, outPixels, outSize);
	}

} // anonymous namespace

TEST_F(OffscreenViewFixture, IsolatedSceneLeavesWorldView) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddCube(level, -1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = CubeView();

	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, before, size));
	u32 left = 0;
	u32 right = 0;
	CountHalves(before, size, left, right);
	ASSERT_GT(left, 40u);
	ASSERT_EQ(right, 0u);

	Handle<Scene> preview = SceneSystem::CreateIsolatedScene("Preview");
	ASSERT_TRUE(preview.IsValid());
	ASSERT_TRUE(AddCube(preview, 1.6f).IsValid());
	AddSun(preview, 12.0f);
	SceneSystem::EndFrame();
	ASSERT_EQ(SceneSystem::GetIsolatedSceneCount(), 1u);

	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	Vec2I afterSize{};
	ASSERT_TRUE(RenderAndRead(target, desc, after, afterSize));
	EXPECT_EQ(afterSize, size);
	EXPECT_EQ(after, before);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(preview);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, IsolatedViewDrawsOnlyItsScene) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<Scene> preview = SceneSystem::CreateIsolatedScene("Preview");
	if (!AddCube(level, -1.6f).IsValid() || !AddCube(preview, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level);
	AddSun(preview);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Handle<Scene> only[] = {preview};
	ViewDesc desc = CubeView();
	desc.scenes = {only, 1};

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, pixels, size));
	u32 left = 0;
	u32 right = 0;
	CountHalves(pixels, size, left, right);
	EXPECT_GT(right, 40u);
	EXPECT_EQ(left, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(preview);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, WorldLightSkipsIsolatedView) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<Scene> preview = SceneSystem::CreateIsolatedScene("Preview");
	if (!AddCube(preview, 0.0f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level, 20.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Handle<Scene> only[] = {preview};
	ViewDesc desc = CubeView();
	desc.scenes = {only, 1};

	Vector<u8> unlit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, unlit, size));
	RGBA ambientOnly = BrightestTexel(unlit, size);

	AddSun(preview, 20.0f);
	SceneSystem::EndFrame();
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderAndRead(target, desc, lit, size));
	RGBA ownRig = BrightestTexel(lit, size);

	EXPECT_GT(ownRig.g, ambientOnly.g + 20u);
	EXPECT_LT(ambientOnly.g, 96u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(preview);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, IsolatedScenesStaySeparate) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> first = SceneSystem::CreateIsolatedScene("First");
	Handle<Scene> second = SceneSystem::CreateIsolatedScene("Second");
	if (!AddCube(first, -1.6f).IsValid() || !AddCube(second, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(second, 20.0f);
	SceneSystem::EndFrame();
	ASSERT_EQ(SceneSystem::GetIsolatedSceneCount(), 2u);

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Handle<Scene> onlyFirst[] = {first};
	ViewDesc desc = CubeView();
	desc.scenes = {onlyFirst, 1};

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, pixels, size));
	u32 left = 0;
	u32 right = 0;
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 40u);
	EXPECT_EQ(right, 0u);
	EXPECT_LT(BrightestTexel(pixels, size).g, 96u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(second);
	SceneSystem::UnloadScene(first);
}

TEST_F(OffscreenViewFixture, MixedSceneViewRefused) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<Scene> preview = SceneSystem::CreateIsolatedScene("Preview");
	if (!AddCube(level, -1.6f).IsValid() || !AddCube(preview, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Handle<Scene> worldOnly[] = {level};
	ViewDesc desc = CubeView();
	desc.scenes = {worldOnly, 1};
	Vector<u8> accepted{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, accepted, size));
	ASSERT_GT(RenderSystem::GetStats().drawCalls, 0u);

	const Handle<Scene> mixed[] = {level, preview};
	desc.scenes = {mixed, 2};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	EXPECT_EQ(RenderSystem::GetStats().drawCalls, 0u);

	Vector<u8> afterRefusal{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, afterRefusal, size));
	EXPECT_EQ(afterRefusal, accepted);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(preview);
	SceneSystem::UnloadScene(level);
}

namespace {

	bool AddTurnedCube(Handle<Scene> scene) {
		Handle<SceneObject> cube = AddCube(scene, 0.0f);
		if (!cube.IsValid()) {
			return false;
		}
		cube->SetLocalRotation(Quat::FromEuler(Vec3(28.0f, 35.0f, 0.0f)));
		return true;
	}

	ViewDesc CloseCubeView() {
		ViewDesc desc;
		desc.view = LookForwardView(Vec3(0.0f, 0.0f, -2.0f));
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
		desc.cameraPosition = Vec3(0.0f, 0.0f, -2.0f);
		desc.clearColor = Color::Black();
		return desc;
	}

	u32 CountLit(const Vector<u8>& pixels, Vec2I size) {
		u32 lit = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				RGBA texel = TexelAt(pixels, size, x, y);
				if (texel.r > 24 || texel.g > 24 || texel.b > 24) {
					++lit;
				}
			}
		}
		return lit;
	}

	u32 CountWire(const Vector<u8>& pixels, Vec2I size) {
		u32 wire = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				RGBA texel = TexelAt(pixels, size, x, y);
				if (texel.r > 180 && texel.g < 80 && texel.b < 80) {
					++wire;
				}
			}
		}
		return wire;
	}

	u32 CountWireOverSurface(const Vector<u8>& wirePixels, const Vector<u8>& shadedPixels, Vec2I size) {
		u32 over = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				RGBA wire = TexelAt(wirePixels, size, x, y);
				RGBA shaded = TexelAt(shadedPixels, size, x, y);
				bool isWire = wire.r > 180 && wire.g < 80 && wire.b < 80;
				bool onSurface = shaded.r > 24 || shaded.g > 24 || shaded.b > 24;
				if (isWire && onSurface) {
					++over;
				}
			}
		}
		return over;
	}

	bool RenderFill(ViewTargetId target, ViewFill fill, Vector<u8>& outPixels, Vec2I& outSize) {
		ViewDesc desc = CloseCubeView();
		desc.fill = fill;
		desc.wireColor = Color32{255, 0, 0, 255};
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		return RenderSystem::ReadbackViewTarget(target, outPixels, outSize);
	}

} // anonymous namespace

TEST_F(OffscreenViewFixture, WireframeDrawsEdgesInsteadOfTheSurface) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!RenderSystem::GetDevice()->SupportsFillMode(RHI::FillMode::Wireframe)) {
		GTEST_SKIP() << "this device has no wireframe fill";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddTurnedCube(level)) {
		GTEST_SKIP();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> shaded{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderFill(target, ViewFill::Solid, shaded, size));
	u32 shadedLit = CountLit(shaded, size);
	ASSERT_GT(shadedLit, 1000u);

	Vector<u8> wire{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderFill(target, ViewFill::Wireframe, wire, size));
	u32 wireLit = CountLit(wire, size);
	EXPECT_GT(wireLit, 0u);
	EXPECT_LT(wireLit, shadedLit / 2) << "wireframe covered " << wireLit << ' ' << shadedLit;
	EXPECT_GT(CountWire(wire, size), 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, WireframeViewDrawsSolidWithoutWireFill) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (RenderSystem::GetDevice()->SupportsFillMode(RHI::FillMode::Wireframe)) {
		GTEST_SKIP() << "this device has wireframe fill";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddTurnedCube(level)) {
		GTEST_SKIP();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> shaded{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderFill(target, ViewFill::Solid, shaded, size));
	ASSERT_GT(CountLit(shaded, size), 1000u);

	for (ViewFill fill : {ViewFill::Wireframe, ViewFill::SolidAndWireframe}) {
		Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
		ASSERT_TRUE(RenderFill(target, fill, drawn, size));
		EXPECT_TRUE(drawn == shaded) << "fill " << static_cast<u32>(fill);
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, ShadedWireframeOverSurface) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!RenderSystem::GetDevice()->SupportsFillMode(RHI::FillMode::Wireframe)) {
		GTEST_SKIP() << "this device has no wireframe fill";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddTurnedCube(level)) {
		GTEST_SKIP();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> shaded{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderFill(target, ViewFill::Solid, shaded, size));
	u32 shadedLit = CountLit(shaded, size);
	ASSERT_GT(shadedLit, 1000u);
	ASSERT_EQ(CountWire(shaded, size), 0u);

	Vector<u8> both{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderFill(target, ViewFill::SolidAndWireframe, both, size));
	EXPECT_GE(CountLit(both, size), shadedLit);
	EXPECT_GT(CountWireOverSurface(both, shaded, size), 450u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, SolidIsDefaultNoWire) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	EXPECT_EQ(ViewDesc{}.fill, ViewFill::Solid);

	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddTurnedCube(level)) {
		GTEST_SKIP();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc = CloseCubeView();
	desc.wireColor = Color32{255, 0, 0, 255};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	EXPECT_GT(CountLit(pixels, size), 1000u);
	EXPECT_EQ(CountWire(pixels, size), 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, RenderersDrawAtOwnTransforms) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddCube(level, -1.6f).IsValid() || !AddCube(level, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, CubeView(), pixels, size));
	u32 left = 0;
	u32 right = 0;
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 40u);
	EXPECT_GT(right, 40u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, MirroredCubeMatchesUnmirrored) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> cube = AddCube(level, 0.0f);
	if (!cube.IsValid()) {
		GTEST_SKIP();
	}
	cube->SetLocalRotation(Quat::FromEuler(Vec3(28.0f, 35.0f, 0.0f)));
	AddSun(level);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> plain{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, CubeView(), plain, size));
	ASSERT_GT(CountLit(plain, size), 400u);

	const Vec3 mirrors[] = {Vec3(-1.0f, 1.0f, 1.0f), Vec3(1.0f, -1.0f, 1.0f), Vec3(1.0f, 1.0f, -1.0f), Vec3(-1.0f, -1.0f, -1.0f)};
	for (const Vec3& scale : mirrors) {
		cube->SetLocalScale(scale);
		SceneSystem::EndFrame();
		Vector<u8> mirrored{GetMemoryResource(MemTag::Graphics)};
		ASSERT_TRUE(RenderAndRead(target, CubeView(), mirrored, size));
		u32 differing = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const RGBA a = TexelAt(plain, size, x, y);
				const RGBA b = TexelAt(mirrored, size, x, y);
				const i32 luma = static_cast<i32>(a.r) + a.g + a.b - b.r - b.g - b.b;
				differing += std::abs(luma) > 15 ? 1 : 0;
			}
		}
		EXPECT_GT(CountLit(mirrored, size), 400u);
		EXPECT_LE(differing, 8u) << scale.x << ' ' << scale.y << ' ' << scale.z;
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, WirePassIndexesPerDraw) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!RenderSystem::GetDevice()->SupportsFillMode(RHI::FillMode::Wireframe)) {
		GTEST_SKIP() << "this device has no wireframe fill";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	if (!AddCube(level, -1.6f).IsValid() || !AddCube(level, 1.6f).IsValid()) {
		GTEST_SKIP();
	}
	AddSun(level);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	ViewDesc desc = CubeView();
	desc.fill = ViewFill::Wireframe;
	desc.wireColor = Color32{255, 0, 0, 255};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAndRead(target, desc, pixels, size));

	ASSERT_GT(CountWire(pixels, size), 0u);
	u32 left = 0;
	u32 right = 0;
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_GT(right, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

namespace {

	class CreatedShaderFixture : public OffscreenViewFixture {
	protected:
		std::filesystem::path _project;
		bool _mountedProject = false;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_project = std::filesystem::temp_directory_path() /
					   ("shalltear_createdshader_" + std::to_string(stamp) + "_" +
						std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_project);
			FileSystem::Mount("project", Path(_project.generic_string()));
			_mountedProject = true;
			OffscreenViewFixture::SetUp();
		}

		void TearDown() override {
			OffscreenViewFixture::TearDown();
			if (_mountedProject) {
				FileSystem::Unmount("project");
			}
			std::error_code ec;
			std::filesystem::remove_all(_project, ec);
		}
	};

} // anonymous namespace

TEST_F(CreatedShaderFixture, CreatedShaderRendersWithMaterialsColor) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Guid shaderGuid = AssetDatabase::CreateAsset(Path("project://New Shader.hlsl"), StringHash("ShaderAsset"));
	ASSERT_TRUE(shaderGuid.IsValid());
	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://New Material.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(materialGuid.IsValid());

	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}

	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	Asset* materialsShaderRef = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(materialsShaderRef, nullptr);
	material->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(materialsShaderRef));
	Vector<str> textureSlots{GetMemoryResource(MemTag::Asset)};
	shader->GetMaterialTextureSlots(textureSlots);
	material->SyncToLayout(shader->GetMaterialParamLayout(), {textureSlots.data(), textureSlots.size()});
	material->SetColor("baseColor", Color(0.0f, 1.0f, 0.0f, 1.0f));

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Created");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));

	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(25.0f, 0.0f, 0.0f)));
	sun->AddComponent<Light>();
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA brightest = BrightestTexel(pixels, size);

	EXPECT_GT(brightest.g, 40u);
	EXPECT_GT(brightest.g, brightest.r * 2u);
	EXPECT_GT(brightest.g, brightest.b * 2u);

	RenderSystem::DestroyViewTarget(target);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

TEST_F(CreatedShaderFixture, MixedMaterialBindsAndRenders) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	constexpr const char* THREE_TEXTURE_SHADER =
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull back\n"
		"#include \"ShalltearCommon.hlsli\"\n"
		"[[vk::push_constant]] ShalltearDrawHeader gDraw;\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {\n"
		"\tfloat3 emissive;\n"
		"\tint mode;\n"
		"};\n"
		"[[vk::binding(1, 1)]] Texture2D texA;\n"
		"[[vk::binding(2, 1)]] SamplerState sampA;\n"
		"[[vk::binding(3, 1)]] Texture2D texB;\n"
		"[[vk::binding(4, 1)]] SamplerState sampB;\n"
		"[[vk::binding(5, 1)]] Texture2D texC;\n"
		"[[vk::binding(6, 1)]] SamplerState sampC;\n"
		"struct VSOutput { float4 positionCS : SV_Position; };\n"
		"VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
		"\tShalltearPerDraw draw = ShalltearLoadPerDraw(gDraw.drawAddress);\n"
		"\tShalltearVertex vertex = ShalltearLoadVertex(draw.vertexAddress, vertexId);\n"
		"\tVSOutput output;\n"
		"\toutput.positionCS = mul(sltViewProjection, ShalltearTransformPosition(draw, vertex.position));\n"
		"\treturn output;\n"
		"}\n"
		"float4 PSMain(VSOutput input) : SV_Target {\n"
		"\tfloat2 uv = float2(0, 0);\n"
		"\tfloat3 sampled = texA.Sample(sampA, uv).rgb * texB.Sample(sampB, uv).rgb * texC.Sample(sampC, uv).rgb;\n"
		"\treturn float4(sampled * emissive * float(mode), 1.0);\n"
		"}\n";

	std::filesystem::path shaderFile = _project / "ThreeTex.hlsl";
	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), str(THREE_TEXTURE_SHADER));
	Guid shaderGuid = AssetDatabase::EnsureAssetIdentity(Path("project://ThreeTex.hlsl"));
	ASSERT_TRUE(shaderGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}

	Vector<str> textureSlots{GetMemoryResource(MemTag::Asset)};
	shader->GetMaterialTextureSlots(textureSlots);
	ASSERT_EQ(textureSlots.size(), 3u);

	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://ThreeTex.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	Asset* materialsShaderRef = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(materialsShaderRef, nullptr);
	material->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(materialsShaderRef));
	material->SyncToLayout(shader->GetMaterialParamLayout(), {textureSlots.data(), textureSlots.size()});
	material->SetVec3("emissive", Vec3(0.1f, 0.4f, 0.05f));
	material->SetInt("mode", 2);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("ThreeTex");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA brightest = BrightestTexel(pixels, size);

	EXPECT_GT(brightest.g, 40u);
	EXPECT_GT(brightest.g, brightest.r);
	EXPECT_GT(brightest.r, brightest.b);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

TEST_F(CreatedShaderFixture, BlockEditReloadsLayout) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	auto shaderSource = [](const char* leadingMember) {
		return str("#pragma shalltear_blend opaque\n"
				   "#pragma shalltear_depth test_write\n"
				   "#pragma shalltear_cull back\n"
				   "#include \"ShalltearCommon.hlsli\"\n"
				   "[[vk::push_constant]] ShalltearDrawHeader gDraw;\n"
				   "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {\n") +
			   leadingMember +
			   "\tfloat4 baseColor;\n"
			   "};\n"
			   "[[vk::binding(1, 1)]] Texture2D baseColorTexture;\n"
			   "[[vk::binding(2, 1)]] SamplerState baseColorSampler;\n"
			   "struct VSOutput { float4 positionCS : SV_Position; };\n"
			   "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
			   "\tShalltearPerDraw draw = ShalltearLoadPerDraw(gDraw.drawAddress);\n"
			   "\tShalltearVertex vertex = ShalltearLoadVertex(draw.vertexAddress, vertexId);\n"
			   "\tVSOutput output;\n"
			   "\toutput.positionCS = mul(sltViewProjection, ShalltearTransformPosition(draw, vertex.position));\n"
			   "\treturn output;\n"
			   "}\n"
			   "float4 PSMain(VSOutput input) : SV_Target {\n"
			   "\treturn baseColorTexture.Sample(baseColorSampler, float2(0, 0)) * baseColor;\n"
			   "}\n";
	};

	std::filesystem::path shaderFile = _project / "Reloading.hlsl";
	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), shaderSource(""));
	Guid shaderGuid = AssetDatabase::EnsureAssetIdentity(Path("project://Reloading.hlsl"));
	ASSERT_TRUE(shaderGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}
	const UniformBlockLayout* before = shader->GetMaterialParamLayout();
	ASSERT_NE(before, nullptr);
	ASSERT_EQ(before->members.size(), 1u);
	ASSERT_EQ(before->members[0].offset, 0u);

	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://Reloading.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	Asset* materialsShaderRef = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(materialsShaderRef, nullptr);
	material->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(materialsShaderRef));
	material->SetColor("baseColor", Color(0.0f, 1.0f, 0.0f, 1.0f));

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Reloading");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	ASSERT_GT(BrightestTexel(pixels, size).g, 40u);

	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), shaderSource("\tfloat4 leading;\n"));
	RenderSystem::NotifyShaderFileChanged(str(shaderFile.generic_string()));
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	const UniformBlockLayout* after = shader->GetMaterialParamLayout();
	ASSERT_NE(after, nullptr);
	ASSERT_EQ(after->members.size(), 2u);
	EXPECT_EQ(after->members[1].name, "baseColor");
	EXPECT_EQ(after->members[1].offset, 16u);

	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA reloaded = BrightestTexel(pixels, size);
	EXPECT_GT(reloaded.g, 40u);
	EXPECT_GT(reloaded.g, reloaded.r * 2u);
	EXPECT_GT(reloaded.g, reloaded.b * 2u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

namespace {

	str TwoKeywordShader() {
		return str("#pragma shalltear_blend opaque\n"
				   "#pragma shalltear_depth test_write\n"
				   "#pragma shalltear_cull back\n"
				   "#pragma shalltear_keyword TINT_GREEN\n"
				   "#pragma shalltear_keyword TINT_BLUE\n"
				   "#include \"ShalltearCommon.hlsli\"\n"
				   "[[vk::push_constant]] ShalltearDrawHeader gDraw;\n"
				   "[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {\n"
				   "\tfloat4 baseColor;\n"
				   "};\n"
				   "struct VSOutput { float4 positionCS : SV_Position; };\n"
				   "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
				   "\tShalltearPerDraw draw = ShalltearLoadPerDraw(gDraw.drawAddress);\n"
				   "\tShalltearVertex vertex = ShalltearLoadVertex(draw.vertexAddress, vertexId);\n"
				   "\tVSOutput output;\n"
				   "\toutput.positionCS = mul(sltViewProjection, ShalltearTransformPosition(draw, vertex.position));\n"
				   "\treturn output;\n"
				   "}\n"
				   "float4 PSMain(VSOutput input) : SV_Target {\n"
				   "\tfloat3 tint = float3(1, 0, 0);\n"
				   "#ifdef TINT_GREEN\n"
				   "\ttint = float3(0, 1, 0);\n"
				   "#endif\n"
				   "#ifdef TINT_BLUE\n"
				   "\ttint = float3(0, 0, 1);\n"
				   "#endif\n"
				   "\treturn float4(tint * baseColor.rgb, 1.0);\n"
				   "}\n");
	}

} // namespace

TEST_F(CreatedShaderFixture, CompilesOnlyUsedCombination) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	std::filesystem::path shaderFile = _project / "Keywords.hlsl";
	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), TwoKeywordShader());
	Guid shaderGuid = AssetDatabase::EnsureAssetIdentity(Path("project://Keywords.hlsl"));
	ASSERT_TRUE(shaderGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}
	ASSERT_EQ(shader->keywords.size(), 2u);
	EXPECT_EQ(shader->variants.size(), 1u);

	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://Keywords.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	Asset* materialsShaderRef = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(materialsShaderRef, nullptr);
	material->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(materialsShaderRef));
	material->SyncToLayout(shader->GetMaterialParamLayout(), {});
	material->SetColor("baseColor", Color::White());

	Vector<str> enabled{GetMemoryResource(MemTag::Asset)};
	enabled.push_back(str("TINT_GREEN"));
	material->SetKeywords({enabled.data(), enabled.size()});
	shader->GetOrCompileVariant({material->keywords.data(), material->keywords.size()});

	EXPECT_EQ(shader->variants.size(), 2u);
	EXPECT_EQ(shader->FindVariant(material->keywordHash), 1u);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Keywords");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA tinted = BrightestTexel(pixels, size);
	EXPECT_GT(tinted.g, 40u);
	EXPECT_GT(tinted.g, tinted.r * 2u);
	EXPECT_GT(tinted.g, tinted.b * 2u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

TEST_F(CreatedShaderFixture, EditRecompilesUsedVariants) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	std::filesystem::path shaderFile = _project / "ReloadKeywords.hlsl";
	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), TwoKeywordShader());
	Guid shaderGuid = AssetDatabase::EnsureAssetIdentity(Path("project://ReloadKeywords.hlsl"));
	ASSERT_TRUE(shaderGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}

	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://ReloadKeywords.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	Asset* materialsShaderRef = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(materialsShaderRef, nullptr);
	material->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(materialsShaderRef));
	material->SyncToLayout(shader->GetMaterialParamLayout(), {});
	material->SetColor("baseColor", Color::White());
	Vector<str> enabled{GetMemoryResource(MemTag::Asset)};
	enabled.push_back(str("TINT_GREEN"));
	material->SetKeywords({enabled.data(), enabled.size()});
	ASSERT_EQ(shader->GetOrCompileVariant({material->keywords.data(), material->keywords.size()}), 1u);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("ReloadKeywords");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA before = BrightestTexel(pixels, size);
	ASSERT_GT(before.g, before.r * 2u);

	str edited = TwoKeywordShader();
	size_t arm = edited.find("\ttint = float3(0, 1, 0);\n");
	ASSERT_NE(arm, str::npos);
	edited.replace(arm, str("\ttint = float3(0, 1, 0);\n").size(), "\ttint = float3(1, 0, 1);\n");
	FileSystem::WriteTextFile(Path(shaderFile.generic_string()), edited);
	RenderSystem::NotifyShaderFileChanged(str(shaderFile.generic_string()));
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	EXPECT_EQ(shader->variants.size(), 2u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA after = BrightestTexel(pixels, size);
	EXPECT_GT(after.r, 40u);
	EXPECT_GT(after.r, after.g);
	EXPECT_GT(after.b, after.g);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

namespace {

	u32 BlendedTexelsAlongADiagonalLine(u32& outDistinct) {
		ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
		EXPECT_NE(target, INVALID_VIEW_TARGET);

		const DebugLine lines[] = {
			{Vec3(-1.5f, -1.5f, 0.0f), Vec3(1.5f, 1.5f, 0.0f), Color32(255, 255, 255, 255)},
		};
		ViewDesc desc;
		desc.view = LookForwardView(Vec3(0.0f, 0.0f, -4.0f));
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
		desc.cameraPosition = Vec3(0.0f, 0.0f, -4.0f);
		desc.clearColor = Color::Black();
		desc.lines = lines;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();

		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		outDistinct = CountDistinct(pixels);

		u32 blended = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				u8 r = TexelAt(pixels, size, x, y).r;
				if (r != 0 && r != 255) {
					++blended;
				}
			}
		}
		RenderSystem::DestroyViewTarget(target);
		return blended;
	}

} // anonymous namespace

TEST_F(MSAAViewFixture, SettingOneStaysSingleSampled) {
	InitializeAt(1);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	u32 distinct = 0;
	EXPECT_EQ(BlendedTexelsAlongADiagonalLine(distinct), 0u);
}

TEST_F(MSAAViewFixture, Setting4AntialiasesEdge) {
	InitializeAt(4);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}
	u32 distinct = 0;
	u32 blended = BlendedTexelsAlongADiagonalLine(distinct);
	EXPECT_GT(blended, 0u);
	EXPECT_GT(distinct, 2u);
}

TEST_F(MSAAViewFixture, PipelinesCompiledOncePerCount) {
	InitializeAt(1);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}

	const Guid low = AssetDatabase::CreateAsset(Path("project://Assets/Low.slprofile"), StringHash("GraphicsProfile"));
	const Guid high = AssetDatabase::CreateAsset(Path("project://Assets/High.slprofile"), StringHash("GraphicsProfile"));
	ASSERT_TRUE(low.IsValid() && high.IsValid());
	static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(low))->msaa = 1;
	static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(high))->msaa = 4;

	GraphicsSettings* settings =
		Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = low.ToString() + ";" + high.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityProfiles");

	u32 ignored = 0;
	auto renderAtLevel = [&](i32 level) -> u32 {
		EXPECT_TRUE(Graphics::SetQualityLevel(level));
		BlendedTexelsAlongADiagonalLine(ignored);
		return RenderSystem::GetStats().livePipelines;
	};

	const u32 afterLow = renderAtLevel(0);
	EXPECT_GT(afterLow, 0u);
	ASSERT_NE(RenderSystem::GetActiveProfile(), nullptr);
	ASSERT_EQ(RenderSystem::GetActiveProfile()->msaa, 1);
	ASSERT_EQ(RenderSystem::GetSampleCount(), 1u);

	const u32 afterHigh = renderAtLevel(1);
	ASSERT_EQ(RenderSystem::GetActiveProfile()->msaa, 4);
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter clamped 4x down";
	}
	const u32 compiledForHigh = afterHigh - afterLow;
	EXPECT_GT(compiledForHigh, 0u);

	EXPECT_EQ(renderAtLevel(0), afterHigh);
	EXPECT_EQ(RenderSystem::GetSampleCount(), 1u);

	EXPECT_EQ(renderAtLevel(1), afterHigh);
	EXPECT_EQ(RenderSystem::GetSampleCount(), 4u);
}

TEST_F(MSAAViewFixture, WindowResolvesAfterCountRaised) {
	InitializeAt(1, true);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	if (!TestPlatform::FindLoadedLibrary("VkLayer_khronos_validation" SLT_TEST_DLL_SUFFIX)) {
		GTEST_SKIP() << "validation layer not installed";
	}
	ScopedValidationWatch watch;

	Handle<Scene> scene = SceneSystem::CreateScene("Window");
	Handle<Camera> camera = SceneSystem::CreateObject("Camera", scene)->AddComponent<Camera>();
	camera->SetClearColor(Color(0.0f, 0.0f, 1.0f, 1.0f));
	WindowDesc windowDesc;
	windowDesc.title = "MSAAViewTest";
	windowDesc.clientSize = {256, 128};
	windowDesc.flags = WindowFlags::Hidden;
	Handle<Window> window = WindowSystem::Create(windowDesc);
	ASSERT_TRUE(window.IsValid());

	auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAsset(Path("project://Assets/Msaa.slprofile")));
	ASSERT_NE(profile, nullptr);
	auto blueAt = [&](i32 samples) {
		profile->msaa = samples;
		for (int frame = 0; frame < 3; ++frame) {
			WindowSystem::PumpEvents();
			SceneSystem::UpdateAll();
			SceneSystem::EndFrame();
			RenderSystem::RenderAll();
		}
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		if (!RenderSystem::ReadbackWindowSceneColor(window, pixels, size) || size != Vec2I{256, 128}) {
			return false;
		}
		const u16* texel = reinterpret_cast<const u16*>(pixels.data()) + (64 * 256 + 128) * 4;
		return Math::HalfToFloat(texel[0]) < 0.1f && Math::HalfToFloat(texel[2]) > 0.5f;
	};

	EXPECT_TRUE(blueAt(1));
	ASSERT_EQ(RenderSystem::GetSampleCount(), 1u);
	const bool raised = blueAt(4);
	const u32 samples = RenderSystem::GetSampleCount();
	const bool lowered = blueAt(1);
	AssetDatabase::UnloadAsset(profile);
	if (samples <= 1) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}
	EXPECT_TRUE(raised);
	EXPECT_TRUE(lowered);
	EXPECT_EQ(RenderSystem::GetSampleCount(), 1u);

	ASSERT_TRUE(watch.Settle());
	EXPECT_EQ(watch.Errors(), 0u) << watch.FirstMessage();
}

TEST_F(MSAAViewFixture, RenderScaleShrinksSceneChain) {
	InitializeAt(1);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	const Guid id = AssetDatabase::CreateAsset(Path("project://Assets/Scale.slprofile"), StringHash("GraphicsProfile"));
	ASSERT_TRUE(id.IsValid());
	auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(id));
	ASSERT_NE(profile, nullptr);

	GraphicsSettings* settings =
		Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = id.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityLevel");

	u32 distinctAtFull = 0;
	profile->renderScale = 1.0f;
	const u32 blendedAtFull = BlendedTexelsAlongADiagonalLine(distinctAtFull);
	const u32 texturesAtFull = RenderSystem::GetStats().liveTextures;
	ASSERT_NE(RenderSystem::GetActiveProfile(), nullptr);
	ASSERT_FLOAT_EQ(RenderSystem::GetActiveProfile()->renderScale, 1.0f);
	ASSERT_EQ(RenderSystem::GetSampleCount(), 1u);
	ASSERT_EQ(blendedAtFull, 0u);

	u32 distinctAtHalf = 0;
	profile->renderScale = 0.5f;
	const u32 blendedAtHalf = BlendedTexelsAlongADiagonalLine(distinctAtHalf);
	const u32 texturesAtHalf = RenderSystem::GetStats().liveTextures;
	ASSERT_FLOAT_EQ(RenderSystem::GetActiveProfile()->renderScale, 0.5f);

	EXPECT_GT(blendedAtHalf, 0u);
	EXPECT_GT(distinctAtHalf, distinctAtFull);
	EXPECT_GT(texturesAtHalf, texturesAtFull);

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -4.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -4.0f);
	desc.clearColor = Color::Black();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	EXPECT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	EXPECT_EQ(size, (Vec2I{64, 64}));
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(MSAAViewFixture, SmallerShadowAtlasIsRecreatedNotIgnored) {
	InitializeAt(1);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	const Guid id = AssetDatabase::CreateAsset(Path("project://Assets/Atlas.slprofile"), StringHash("GraphicsProfile"));
	ASSERT_TRUE(id.IsValid());
	auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(id));
	ASSERT_NE(profile, nullptr);
	profile->shadowAtlasSize = 512;

	GraphicsSettings* settings =
		Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = id.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityLevel");

	u32 ignored = 0;
	BlendedTexelsAlongADiagonalLine(ignored);
	ASSERT_NE(RenderSystem::GetActiveProfile(), nullptr);
	EXPECT_EQ(RenderSystem::GetActiveProfile()->shadowAtlasSize, 512);

	profile->shadowAtlasSize = 300;
	BlendedTexelsAlongADiagonalLine(ignored);
	EXPECT_EQ(profile->shadowAtlasSize, 300);

	EXPECT_TRUE(RenderSystem::IsRenderingAvailable());
}

TEST_F(MSAAViewFixture, UnofferedCountIsClampedDownNotRefused) {
	InitializeAt(64);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	u32 resolved = RenderSystem::GetSampleCount();
	EXPECT_GE(resolved, 1u);
	EXPECT_LT(resolved, 64u);
	EXPECT_EQ(resolved & (resolved - 1), 0u);
}

namespace {

	class ShadowViewFixture : public ::testing::Test {
	protected:
		bool _mounted = false;
		bool _projectMounted = false;
		bool _up = false;
		std::filesystem::path _root;
		Guid _profileId;

		void InitializeWith() {
			static std::atomic<u64> counter{0};
			u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_shadow_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");

			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			Settings::Initialize(paths);

			std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			_projectMounted = true;
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
			_up = true;
		}

		template <typename Tune>
		void UseProfile(Tune&& tune) {
			if (!_profileId.IsValid()) {
				_profileId = AssetDatabase::CreateAsset(Path("project://Assets/Test.slprofile"), StringHash("GraphicsProfile"));
				ASSERT_TRUE(_profileId.IsValid());
			}
			Asset* asset = AssetDatabase::LoadAssetByGuid(_profileId);
			ASSERT_NE(asset, nullptr);
			tune(*static_cast<GraphicsProfile*>(asset));

			GraphicsSettings* settings =
				Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			ASSERT_NE(settings, nullptr);
			settings->qualityProfiles = _profileId.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
		}

		void ShutdownSystems() {
			if (!_up) {
				return;
			}
			_up = false;
			_profileId = {};
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
				_mounted = false;
			}
			if (_projectMounted) {
				FileSystem::Unmount("project");
				_projectMounted = false;
			}
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		void TearDown() override { ShutdownSystems(); }

		Handle<Light> BuildOccludedScene(Handle<Scene> scene, Handle<MeshAsset> cube) {
			Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
			ground->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
			ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
			ground->AddComponent<MeshRenderer>()->SetMesh(cube);

			Handle<SceneObject> block = SceneSystem::CreateObject("Occluder", scene);
			block->SetLocalPosition(Vec3(1.1f, 3.4f, -0.6f));
			block->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
			block->AddComponent<MeshRenderer>()->SetMesh(cube);

			Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
			sun->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
			Handle<Light> light = sun->AddComponent<Light>();
			light->SetIntensity(2.0f);
			return light;
		}

		void RenderTo(ViewTargetId target, Vector<u8>& pixels, Vec2I& size) {
			RenderFrom(target, Vec3(-6.0f, 11.0f, -15.0f), Vec3(0.5f, 0.0f, 0.0f), pixels, size);
		}

		void SubmitFrom(ViewTargetId target, const Vec3& eye, bool retainCascadeFit) {
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, Vec3::Zero());
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			desc.retainCascadeFit = retainCascadeFit;
			RenderSystem::SubmitView(target, desc);
		}

		void SubmitFrozen(ViewTargetId target, const Vec3& eye, const Vec3& fitEye) {
			const Mat4 fitView = Mat4::LookAt(fitEye, Vec3::Zero());
			const Mat4 fitProjection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, Vec3::Zero());
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			desc.retainCascadeFit = true;
			desc.shadowFitView = &fitView;
			desc.shadowFitProjection = &fitProjection;
			RenderSystem::SubmitView(target, desc);
		}

		void SubmitOverlay(ViewTargetId target, DebugOverlay overlay, DebugView view = DebugView::None) {
			const Vec3 eye(-6.0f, 11.0f, -15.0f);
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, Vec3(0.5f, 0.0f, 0.0f));
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			desc.debugOverlay = overlay;
			desc.debugView = view;
			RenderSystem::SubmitView(target, desc);
		}

		u32 FitOf(ViewTargetId target, Mat4& outFirst) {
			CascadeFit fits[MAX_SHADOW_CASCADES];
			const u32 count = RenderSystem::GetCascadeFit(target, {fits, std::size(fits)});
			if (count > 0) {
				outFirst = fits[0].viewProjection;
			}
			return count;
		}

		void RenderFrom(ViewTargetId target, const Vec3& eye, const Vec3& lookAt, Vector<u8>& pixels, Vec2I& size) {
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, lookAt);
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
			desc.cameraPosition = eye;
			desc.clearColor = Color::Black();
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		}

		Handle<Light> BuildPunctualRig(Handle<Scene> scene, Handle<MeshAsset> cube,
									   const Vec3& axis, LightType type) {
			Handle<SceneObject> lightObject = SceneSystem::CreateObject("Punctual", scene);
			lightObject->SetLocalPosition(Vec3::Zero());
			lightObject->SetLocalRotation(Quat::LookRotation(axis.Normalized()));
			Handle<Light> light = lightObject->AddComponent<Light>();
			light->SetLightType(type);
			light->SetRange(60.0f);
			light->SetIntensity(500.0f);
			light->SetSpotAngleDeg(70.0f);

			Handle<SceneObject> receiver = SceneSystem::CreateObject("Receiver", scene);
			receiver->SetLocalPosition(axis * 12.0f);
			receiver->SetLocalScale(Vec3(9.0f, 9.0f, 9.0f));
			receiver->AddComponent<MeshRenderer>()->SetMesh(cube);

			Handle<SceneObject> blocker = SceneSystem::CreateObject("Blocker", scene);
			blocker->SetLocalPosition(axis * 3.5f);
			blocker->SetLocalScale(Vec3(1.6f, 1.6f, 1.6f));
			blocker->AddComponent<MeshRenderer>()->SetMesh(cube);
			return light;
		}
	};

	Vec3 PerpendicularTo(const Vec3& axis) {
		const Vec3 seed = Math::Abs(axis.Normalized().y) > 0.9f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
		return Vec3::Cross(axis, seed).Normalized();
	}

	u32 Luma(const RGBA& texel) {
		return static_cast<u32>(texel.r) + texel.g + texel.b;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, OccluderOnlyDarkens) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Shadows");
	Handle<Light> sun = BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> again{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);
	sun->SetCastShadows(true);
	RenderTo(target, again, size);

	ASSERT_EQ(shadowed.size(), unshadowed.size());
	u32 darker = 0;
	u32 brighter = 0;
	u32 identical = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const u32 withShadow = Luma(TexelAt(shadowed, size, x, y));
			const u32 without = Luma(TexelAt(unshadowed, size, x, y));
			if (withShadow + 3 < without) {
				++darker;
			} else if (withShadow > without + 3) {
				++brighter;
			} else {
				++identical;
			}
		}
	}
	EXPECT_GT(darker, 50u);
	EXPECT_EQ(brighter, 0u) << brighter;
	EXPECT_GT(identical, 100u);
	EXPECT_EQ(shadowed, again);

	GraphicsStats stats = RenderSystem::GetStats();
	EXPECT_EQ(stats.shadowLights, 1u);
	EXPECT_EQ(stats.shadowMapsRendered, 4u) << stats.shadowMapsRendered << " maps rendered";

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, LODFadeDithersShadowCasters) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Shadows");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);
	auto caster = [&](const Vec3& at) {
		Handle<SceneObject> block = SceneSystem::CreateObject("Caster", scene);
		block->SetLocalPosition(at);
		block->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
		Handle<MeshRenderer> renderer = block->AddComponent<MeshRenderer>();
		renderer->SetMesh(cube);
		renderer->SetCastShadows(ShadowCasting::ShadowsOnly);
		return block;
	};
	Handle<SceneObject> first = caster(Vec3(1.1f, 3.4f, -0.6f));
	Handle<SceneObject> second = caster(Vec3(-4.9f, 3.4f, -0.6f));
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);
	Handle<LODGroup> group = SceneSystem::CreateObject("Group", scene)->AddComponent<LODGroup>();
	group->AddLevel(0.2f).objects.push_back(first);
	group->AddLevel(0.01f).objects.push_back(second);
	group->SetFadeMode(LODFadeMode::AnimatedCrossFade);
	group->SetCrossFadeDuration(0.5f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	f64 clock = 10.0;
	Vec2I size{};
	auto render = [&](Vector<u8>& pixels) {
		const Vec3 eye(-6.0f, 11.0f, -15.0f);
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, Vec3(0.5f, 0.0f, 0.0f));
		desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		desc.time = &clock;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	};
	Vector<u8> onlyFirst{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> halfway{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> onlySecond{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	render(onlyFirst);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	group->EditLevel(0).screenRelativeHeight = 0.9f;
	render(halfway);
	EXPECT_EQ(halfway, onlyFirst);
	clock = 10.25;
	render(halfway);
	clock = 10.6;
	render(onlySecond);
	sun->SetCastShadows(false);
	render(unshadowed);

	f64 darkFirst = 0.0;
	f64 darkSecond = 0.0;
	f64 halfFirst = 0.0;
	f64 halfSecond = 0.0;
	u32 regionFirst = 0;
	u32 regionSecond = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const f64 lit = Luma(TexelAt(unshadowed, size, x, y));
			const f64 byFirst = lit - Luma(TexelAt(onlyFirst, size, x, y));
			const f64 bySecond = lit - Luma(TexelAt(onlySecond, size, x, y));
			const f64 mid = lit - Luma(TexelAt(halfway, size, x, y));
			if (byFirst > 20.0 && bySecond < 3.0) {
				++regionFirst;
				darkFirst += byFirst;
				halfFirst += mid;
			} else if (bySecond > 20.0 && byFirst < 3.0) {
				++regionSecond;
				darkSecond += bySecond;
				halfSecond += mid;
			}
		}
	}
	ASSERT_GT(regionFirst, 40u);
	ASSERT_GT(regionSecond, 40u);
	EXPECT_NEAR(halfFirst / darkFirst, 0.5, 0.2) << regionFirst;
	EXPECT_NEAR(halfSecond / darkSecond, 0.5, 0.2) << regionSecond;

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, MirroredQuadCastsSameShadow) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* cubeAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	Asset* quadAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Quad.primitive"));
	ASSERT_NE(cubeAsset, nullptr);
	ASSERT_NE(quadAsset, nullptr);

	Handle<Scene> scene = SceneSystem::CreateScene("Shadows");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(cubeAsset)));

	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);

	Handle<SceneObject> caster = SceneSystem::CreateObject("Caster", scene);
	caster->SetLocalPosition(Vec3(1.1f, 3.4f, -0.6f));
	caster->SetLocalRotation(Quat::LookRotation(-sunObject->TransformDirection(Vec3::Forward()).Normalized()));
	caster->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
	caster->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(quadAsset)));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> plain{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, plain, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);
	sun->SetCastShadows(true);

	auto countDiffering = [&](const Vector<u8>& a, const Vector<u8>& b) {
		u32 differing = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const i32 delta = static_cast<i32>(Luma(TexelAt(a, size, x, y))) - static_cast<i32>(Luma(TexelAt(b, size, x, y)));
				differing += std::abs(delta) > 6 ? 1 : 0;
			}
		}
		return differing;
	};
	ASSERT_GT(countDiffering(plain, unshadowed), 50u);

	const Vec3 mirrors[] = {Vec3(-3.0f, 3.0f, 3.0f), Vec3(-3.0f, -3.0f, 3.0f)};
	for (const Vec3& scale : mirrors) {
		caster->SetLocalScale(scale);
		SceneSystem::EndFrame();
		Vector<u8> mirrored{GetMemoryResource(MemTag::Graphics)};
		RenderTo(target, mirrored, size);
		EXPECT_GT(countDiffering(mirrored, unshadowed), 50u) << scale.x << ' ' << scale.y;
		EXPECT_LE(countDiffering(mirrored, plain), 8u) << scale.x << ' ' << scale.y;
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, NonCasterRendersNoMaps) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Shadows");
	Handle<Light> sun = BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	sun->SetCastShadows(false);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, pixels, size);

	GraphicsStats stats = RenderSystem::GetStats();
	EXPECT_EQ(stats.shadowLights, 0u);
	EXPECT_EQ(stats.shadowMapsRendered, 0u);

	sun->SetCastShadows(true);
	RenderTo(target, pixels, size);
	stats = RenderSystem::GetStats();
	EXPECT_EQ(stats.shadowLights, 1u);
	EXPECT_EQ(stats.shadowMapsRendered, 4u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

namespace {

	constexpr const char* CASCADE_PROBE_SOURCE =
		"#pragma shalltear_template lit\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tuint code = ShalltearCascadeOf(ShalltearViewDepth(input.positionWS)) + 1;\n"
		"\tsurface.baseColor = baseColor.rgb;\n"
		"\tsurface.emissive = float3((code & 1) ? 1.0 : 0.0, (code & 2) ? 1.0 : 0.0, (code & 4) ? 1.0 : 0.0);\n"
		"}\n";

	u32 DecodeCascadeCode(const RGBA& texel) {
		if (Luma(texel) < 120) {
			return 0;
		}
		return (texel.r > 150 ? 1u : 0u) | (texel.g > 150 ? 2u : 0u) | (texel.b > 150 ? 4u : 0u);
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, BoundaryTexelUsesSplitCascade) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	constexpr f32 PROBE_SHADOW_DISTANCE = 40.0f;
	constexpr u32 PROBE_CASCADES = 4;
	constexpr f32 PROBE_NEAR = 0.1f;
	InitializeWith();
	f32 first = 0.0f;
	UseProfile([&first](GraphicsProfile& profile) {
		profile.shadowDistance = PROBE_SHADOW_DISTANCE;
		first = profile.shadowFirstCascadeDistance;
	});
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	std::filesystem::path project = _root / "Assets";
	std::filesystem::create_directories(project);
	FileSystem::Mount("project", Path(project.generic_string()));

	Guid shaderGuid = AssetDatabase::CreateAsset(Path("project://CascadeProbe.hlsl"), StringHash("ShaderAsset"));
	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://CascadeProbe.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(shaderGuid.IsValid());
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		FileSystem::Unmount("project");
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}
	FileSystem::WriteTextFile(Path("project://CascadeProbe.hlsl"), str(CASCADE_PROBE_SOURCE));
	ASSERT_TRUE(shader->Import(FileSystem::Resolve(Path("project://CascadeProbe.hlsl"))));

	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	material->shader = Handle<ShaderAsset>(shader);
	Vector<str> textureSlots{GetMemoryResource(MemTag::Asset)};
	shader->GetMaterialTextureSlots(textureSlots);
	material->SyncToLayout(shader->GetMaterialParamLayout(), {textureSlots.data(), textureSlots.size()});

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Cascades");
	Handle<SceneObject> marker = SceneSystem::CreateObject("Marker", scene);
	Handle<MeshRenderer> markerRenderer = marker->AddComponent<MeshRenderer>();
	markerRenderer->SetMesh(cube);
	markerRenderer->SetMaterial(0, Handle<MaterialAsset>(material));

	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	sun->AddComponent<Light>();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	auto renderAtDepth = [&](f32 depth) {
		marker->SetLocalPosition(Vec3(0.0f, 0.0f, depth));
		marker->SetLocalScale(Vec3(depth * 0.12f, depth * 0.12f, 0.02f));
		SceneSystem::EndFrame();

		ViewDesc desc;
		desc.view = Mat4::LookAt(Vec3::Zero(), Vec3(0.0f, 0.0f, 1.0f));
		desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, PROBE_NEAR, 500.0f);
		desc.cameraPosition = Vec3::Zero();
		desc.clearColor = Color::Black();
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		RenderSystem::ReadbackViewTarget(target, pixels, size);
		return DecodeCascadeCode(BrightestTexel(pixels, size));
	};

	const GraphicsInternal::CascadeSplits splits =
		GraphicsInternal::SolveCascadeSplits(PROBE_NEAR, PROBE_SHADOW_DISTANCE, PROBE_CASCADES, first);
	ASSERT_EQ(splits.count, PROBE_CASCADES);

	Vector<f32> depths{GetMemoryResource(MemTag::Graphics)};
	for (u32 i = 0; i < splits.count; ++i) {
		depths.push_back((splits.depths[i] + splits.depths[i + 1]) * 0.5f);
	}
	for (u32 boundary = 1; boundary < splits.count; ++boundary) {
		depths.push_back(splits.depths[boundary] * 0.97f);
		depths.push_back(splits.depths[boundary] * 1.03f);
	}

	for (f32 depth : depths) {
		const u32 expected = GraphicsInternal::SelectCascade(splits, depth) + 1;
		const u32 actual = renderAtDepth(depth);
		EXPECT_EQ(actual, expected);
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
	FileSystem::Unmount("project");
}

TEST_F(ShadowViewFixture, HighTierCascade0UnderCentimetre) {
	InitializeWith();
	str projectPath;
	ASSERT_TRUE(ProjectOps::CreateProject(_root.generic_string(), "Probe", projectPath));
	GraphicsProfile high;
	ASSERT_TRUE(high.Import(Path((std::filesystem::path(projectPath) / "Assets" / "Settings" / "3 High.slprofile").generic_string())));
	UseProfile([&high](GraphicsProfile& profile) {
		profile.shadowDistance = high.shadowDistance;
		profile.shadowCascades = high.shadowCascades;
		profile.shadowFirstCascadeDistance = high.shadowFirstCascadeDistance;
		profile.shadowAtlasSize = high.shadowAtlasSize;
		profile.shadowPcfTaps = high.shadowPcfTaps;
	});
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* cubeAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	Asset* planeAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Plane.primitive"));
	Asset* materialAsset = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
	ASSERT_NE(cubeAsset, nullptr);
	ASSERT_NE(planeAsset, nullptr);
	ASSERT_NE(materialAsset, nullptr);
	const Handle<MaterialAsset> material(static_cast<MaterialAsset*>(materialAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Report");
	EditorSceneOps::PopulateNewScene(scene);
	Handle<Camera> camera;
	for (u32 index = 0; index < scene->GetRootCount(); ++index) {
		if (Handle<SceneObject> root = scene->GetRoot(index); root.IsValid() && root->GetComponent<Camera>().IsValid()) {
			camera = root->GetComponent<Camera>();
		}
	}
	ASSERT_TRUE(camera.IsValid());

	Handle<SceneObject> plane = SceneSystem::CreateObject("Plane", scene);
	Handle<MeshRenderer> planeRenderer = plane->AddComponent<MeshRenderer>();
	planeRenderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(planeAsset)));
	planeRenderer->SetMaterial(0, material);
	Handle<SceneObject> cube = SceneSystem::CreateObject("Cube", scene);
	cube->SetLocalPosition(Vec3(0.0f, 0.5f, 0.0f));
	Handle<MeshRenderer> cubeRenderer = cube->AddComponent<MeshRenderer>();
	cubeRenderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(cubeAsset)));
	cubeRenderer->SetMaterial(0, material);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({1280, 720});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye(0.0f, 6.0f, 0.001f);
	ViewDesc desc;
	desc.view = Mat4::LookAt(eye, Vec3::Zero());
	desc.projection = camera->BuildProjection(1280.0f / 720.0f);
	desc.cameraPosition = eye;
	desc.clearColor = Color::Black();
	desc.retainCascadeFit = true;
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	CascadeFit fits[MAX_SHADOW_CASCADES];
	const u32 count = RenderSystem::GetCascadeFit(target, {fits, std::size(fits)});
	ASSERT_EQ(count, static_cast<u32>(high.shadowCascades));
	EXPECT_LE(fits[0].worldTexelSize, 0.01f) << fits[0].farDepth << " m";
	EXPECT_FLOAT_EQ(fits[count - 1].farDepth, high.shadowDistance);

	u32 receiver = 0;
	while (receiver + 1 < count && fits[receiver].farDepth < 6.0f) {
		++receiver;
	}
	EXPECT_LT(fits[receiver].worldTexelSize, 0.025f);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(planeAsset);
	AssetDatabase::UnloadAsset(cubeAsset);
}

TEST_F(ShadowViewFixture, Cascade0EndsWhereProfileSays) {
	constexpr f32 DISTANCE = 60.0f;
	constexpr f32 FIRST = 5.0f;
	InitializeWith();
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = DISTANCE;
		profile.shadowFirstCascadeDistance = FIRST;
	});
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Counts");
	BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	SceneSystem::EndFrame();
	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	for (i32 count = 1; count <= static_cast<i32>(MAX_SHADOW_CASCADES); ++count) {
		UseProfile([count](GraphicsProfile& profile) { profile.shadowCascades = count; });
		SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
		RenderSystem::RenderAll();

		CascadeFit fits[MAX_SHADOW_CASCADES];
		ASSERT_EQ(RenderSystem::GetCascadeFit(target, {fits, std::size(fits)}), static_cast<u32>(count));
		EXPECT_FLOAT_EQ(fits[count - 1].farDepth, DISTANCE) << count << " cascades";
		if (count == 1) {
			continue;
		}
		EXPECT_NEAR(fits[0].farDepth, FIRST, 1e-3f) << count << " cascades";
		const f32 ratio = std::pow(DISTANCE / FIRST, 1.0f / static_cast<f32>(count - 1));
		for (i32 i = 0; i + 1 < count; ++i) {
			EXPECT_NEAR(fits[i + 1].farDepth / fits[i].farDepth, ratio, 1e-3f) << "cascade " << i + 1 << " of " << count;
		}
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, CrowdedSceneDrawsAllCubes) {
	constexpr i32 SIDE = 110;
	InitializeWith();
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = 400.0f;
		profile.shadowCascades = 1;
	});
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("Crowd");
	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	sun->AddComponent<Light>()->SetIntensity(2.0f);
	auto addCube = [&](i32 x, i32 z) {
		Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
		object->SetLocalPosition(Vec3(static_cast<f32>(x) * 2.0f, 0.5f, static_cast<f32>(z) * 2.0f));
		object->AddComponent<MeshRenderer>()->SetMesh(cube);
	};

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	auto drawCalls = [&]() {
		SceneSystem::EndFrame();
		RenderFrom(target, Vec3(0.0f, 300.0f, -1.0f), Vec3::Zero(), pixels, size);
		return UnbatchedDraws();
	};

	addCube(0, 0);
	const u32 one = drawCalls();
	if (RenderSystem::GetStats().shadowMapsRendered == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	addCube(1, 0);
	const u32 perCube = drawCalls() - one;
	ASSERT_GE(perCube, 2u);

	for (i32 z = -SIDE / 2; z < SIDE / 2; ++z) {
		for (i32 x = -SIDE / 2; x < SIDE / 2; ++x) {
			if (z != 0 || (x != 0 && x != 1)) {
				addCube(x, z);
			}
		}
	}
	const u32 expected = one + perCube * (SIDE * SIDE - 1);
	EXPECT_EQ(drawCalls(), expected);
	EXPECT_EQ(drawCalls(), expected);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, OldProfileKeepsNearFieldSharp) {
	constexpr const char* SAVED_BEFORE_X54 =
		"{\n"
		"\t\"_type\": \"GraphicsProfile\",\n"
		"\t\"assetId\": \"0000000000000000-0000000000000000\",\n"
		"\t\"virtualPath\": \"\",\n"
		"\t\"msaa\": 4,\n"
		"\t\"renderScale\": 1,\n"
		"\t\"tonemap\": \"Neutral\",\n"
		"\t\"lightsPerView\": 256,\n"
		"\t\"lightsPerCluster\": 32,\n"
		"\t\"shadowDistance\": 150,\n"
		"\t\"shadowCascades\": 4,\n"
		"\t\"shadowCascadeLambda\": 0.5,\n"
		"\t\"shadowPcfTaps\": 3,\n"
		"\t\"shadowAtlasSize\": 2048,\n"
		"\t\"transparentReceiveShadows\": true,\n"
		"\t\"reflectionProbeResolution\": 128\n"
		"}\n";
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	ASSERT_TRUE(FileSystem::WriteTextFile(Path("project://Assets/Saved.slprofile"), str(SAVED_BEFORE_X54)));
	AssetDatabase::ScanProjectDirectory();
	const Guid saved = AssetDatabase::LookupGuid(Path("project://Assets/Saved.slprofile"));
	ASSERT_TRUE(saved.IsValid());
	GraphicsSettings* settings =
		Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
	ASSERT_NE(settings, nullptr);
	settings->qualityProfiles = saved.ToString();
	settings->qualityLevel = 0;
	Settings::NotifyChanged("Graphics", "qualityLevel");

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Saved");
	BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	SceneSystem::EndFrame();
	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
	RenderSystem::RenderAll();

	const f32 ratio = std::pow(150.0f / 4.0f, 1.0f / 3.0f);
	CascadeFit fits[MAX_SHADOW_CASCADES];
	ASSERT_EQ(RenderSystem::GetCascadeFit(target, {fits, std::size(fits)}), 4u);
	EXPECT_NEAR(fits[0].farDepth, 4.0f, 1e-3f);
	EXPECT_NEAR(fits[1].farDepth, 4.0f * ratio, 1e-3f);
	EXPECT_NEAR(fits[2].farDepth, 4.0f * ratio * ratio, 1e-2f);
	EXPECT_FLOAT_EQ(fits[3].farDepth, 150.0f);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, TurningSunEdgesCalmFarFromOrigin) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	ViewTargetId target = RenderSystem::CreateViewTarget({256, 256});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Vec3 places[2] = {Vec3::Zero(), Vec3(192.0f, 0.0f, 160.0f)};
	u32 changed[2] = {};
	u32 shadowLights = 0;
	for (u32 p = 0; p < 2; ++p) {
		Handle<Scene> scene = SceneSystem::CreateScene("TurningSun");
		auto addBox = [&](const Vec3& position, const Vec3& scale) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Box", scene);
			object->SetLocalPosition(places[p] + position);
			object->SetLocalScale(scale);
			object->AddComponent<MeshRenderer>()->SetMesh(cube);
		};
		addBox(Vec3(0.0f, -0.2f, 6.0f), Vec3(40.0f, 0.4f, 40.0f));
		for (i32 i = 0; i < 9; ++i) {
			addBox(Vec3(-2.0f + 0.5f * static_cast<f32>(i), 0.75f, 4.0f), Vec3(0.05f, 1.5f, 0.05f));
		}
		Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
		sun->AddComponent<Light>()->SetIntensity(2.0f);

		Vector<u8> previous{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		for (u32 frame = 0; frame < 13; ++frame) {
			const f32 elevation = 40.0f * Math::DEG_TO_RAD;
			const f32 azimuth = 0.5f + 3.6e-5f * static_cast<f32>(frame);
			sun->SetLocalRotation(Quat::LookRotation(
				Vec3(std::cos(elevation) * std::sin(azimuth), -std::sin(elevation), std::cos(elevation) * std::cos(azimuth))));
			SceneSystem::EndFrame();
			RenderFrom(target, places[p] + Vec3(0.0f, 1.6f, -1.0f), places[p] + Vec3(0.0f, 0.0f, 4.0f), pixels, size);
			shadowLights += RenderSystem::GetStats().shadowLights;
			for (size_t i = 0; frame > 0 && i < pixels.size(); i += 4) {
				bool differs = false;
				for (size_t c = 0; c < 3; ++c) {
					differs = differs || std::abs(static_cast<i32>(pixels[i + c]) - static_cast<i32>(previous[i + c])) > 12;
				}
				changed[p] += differs ? 1u : 0u;
			}
			std::swap(previous, pixels);
		}
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
	}
	RenderSystem::DestroyViewTarget(target);
	AssetDatabase::UnloadAsset(meshAsset);
	if (shadowLights == 0) {
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	EXPECT_GT(changed[0], 0u);
	EXPECT_LE(changed[1], changed[0] * 2 + 64) << changed[0] << " at origin";
}

namespace {

	f32 sRGBToLinear(u8 value) {
		const f32 c = static_cast<f32>(value) / 255.0f;
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}

	class ShadowFilterFixture : public ShadowViewFixture {
	protected:
		static constexpr i32 PIXELS = 512;
		static constexpr i32 ATLAS = 512;
		static constexpr f32 EYE_HEIGHT = 5.0f;

		Handle<Scene> _scene;
		Handle<SceneObject> _ground;
		Handle<Light> _light;
		Asset* _cube = nullptr;
		Asset* _material = nullptr;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Vec3 _center;
		f32 _window = 1.0f;
		Vector<u8> _unshadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> _ambient{GetMemoryResource(MemTag::Graphics)};

		void TearDown() override {
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
			}
			if (_material) {
				AssetDatabase::UnloadAsset(_material);
			}
			if (_cube) {
				AssetDatabase::UnloadAsset(_cube);
			}
			ShadowViewFixture::TearDown();
		}

		void BuildRig(const Vec3& travel, f32 distance) {
			InitializeWith();
			UseProfile([distance](GraphicsProfile& profile) {
				profile.shadowCascades = 1;
				profile.shadowDistance = distance;
				profile.shadowAtlasSize = ATLAS;
			});
			if (!RenderSystem::IsRenderingAvailable()) {
				GTEST_SKIP() << "no Vulkan device available";
			}
			ASSERT_TRUE(_mounted);
			_cube = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
			_material = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
			ASSERT_NE(_cube, nullptr);
			ASSERT_NE(_material, nullptr);
			_scene = SceneSystem::CreateScene("Filter");
			_ground = Box("Ground", Vec3(0.0f, -0.1f, 0.0f), Vec3(8.0f, 0.2f, 8.0f));
			Handle<SceneObject> sun = SceneSystem::CreateObject("Light", _scene);
			sun->SetLocalRotation(Quat::LookRotation(travel));
			_light = sun->AddComponent<Light>();
			_light->SetIntensity(1.5f);
			_target = RenderSystem::CreateViewTarget({PIXELS, PIXELS});
			ASSERT_NE(_target, INVALID_VIEW_TARGET);
		}

		Handle<SceneObject> Box(const char* name, const Vec3& position, const Vec3& scale) {
			Handle<SceneObject> box = SceneSystem::CreateObject(name, _scene);
			box->SetLocalPosition(position);
			box->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = box->AddComponent<MeshRenderer>();
			renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(_cube)));
			renderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(_material)));
			return box;
		}

		Mat4 ViewMatrix() const { return Mat4::LookAt(_center + Vec3(0.0f, EYE_HEIGHT, 0.0f), _center, Vec3(0.0f, 0.0f, 1.0f)); }
		Mat4 Projection() const {
			const f32 half = _window * 0.5f;
			return Mat4::OrthographicReverseZ(-half, half, -half, half, 0.1f, 20.0f);
		}

		void Render(Vector<u8>& pixels) {
			ViewDesc desc;
			desc.view = ViewMatrix();
			desc.projection = Projection();
			desc.cameraPosition = _center + Vec3(0.0f, EYE_HEIGHT, 0.0f);
			desc.clearColor = Color::Black();
			desc.retainCascadeFit = true;
			RenderSystem::SubmitView(_target, desc);
			RenderSystem::RenderAll();
			Vec2I size{};
			ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_target, pixels, size));
			ASSERT_EQ(size.x, PIXELS);
			ASSERT_EQ(size.y, PIXELS);
		}

		void RenderReferences() {
			_light->SetCastShadows(false);
			Render(_unshadowed);
			_light->SetCastShadows(true);
			const f32 intensity = _light->GetIntensity();
			_light->SetIntensity(0.0f);
			Render(_ambient);
			_light->SetIntensity(intensity);
			u8 brightest = 0;
			for (size_t i = 0; i < _unshadowed.size(); i += 4) {
				brightest = Math::Max(brightest, Math::Max(_unshadowed[i], Math::Max(_unshadowed[i + 1], _unshadowed[i + 2])));
			}
			ASSERT_LT(brightest, 250);
			ASSERT_GT(brightest, 100);
		}

		void ShadowFactor(Vector<f32>& out) {
			Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
			Render(shadowed);
			ASSERT_EQ(shadowed.size(), _unshadowed.size());
			out.assign(static_cast<size_t>(PIXELS) * PIXELS, 1.0f);
			for (size_t i = 0; i < out.size(); ++i) {
				f32 light = 0.0f;
				f32 received = 0.0f;
				for (size_t c = 0; c < 3; ++c) {
					const f32 ambient = sRGBToLinear(_ambient[i * 4 + c]);
					light += sRGBToLinear(_unshadowed[i * 4 + c]) - ambient;
					received += sRGBToLinear(shadowed[i * 4 + c]) - ambient;
				}
				out[i] = light > 1e-3f ? received / light : 1.0f;
			}
		}

		Vec3 GroundAt(f32 x, f32 y) const {
			const f32 ndcX = (x + 0.5f) / static_cast<f32>(PIXELS) * 2.0f - 1.0f;
			const f32 ndcY = 1.0f - (y + 0.5f) / static_cast<f32>(PIXELS) * 2.0f;
			const Vec4 world = (Projection() * ViewMatrix()).Inverse() * Vec4(ndcX, ndcY, 0.5f, 1.0f);
			return Vec3(world.x / world.w, 0.0f, world.z / world.w);
		}

		Vec2 AtlasTexel(const Mat4& cascade, const Vec3& point) const {
			const Vec4 clip = cascade * Vec4(point.x, point.y, point.z, 1.0f);
			return Vec2((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(ATLAS),
						(0.5f - clip.y / clip.w * 0.5f) * static_cast<f32>(ATLAS));
		}

		Mat4 Cascade() {
			CascadeFit fits[MAX_SHADOW_CASCADES];
			EXPECT_EQ(RenderSystem::GetCascadeFit(_target, {fits, std::size(fits)}), 1u);
			return fits[0].viewProjection;
		}

		void Row(const Vector<f32>& factor, i32 y, std::vector<Vec2>& out) const {
			out.clear();
			for (i32 x = 0; x < PIXELS; ++x) {
				out.emplace_back(GroundAt(static_cast<f32>(x), static_cast<f32>(y)).x,
								 factor[static_cast<size_t>(y) * PIXELS + x]);
			}
			std::sort(out.begin(), out.end(), [](const Vec2& a, const Vec2& b) { return a.x < b.x; });
		}

		static f32 HalfShadowX(const std::vector<Vec2>& row, f32 from = -1e9f) {
			for (size_t i = 0; i + 1 < row.size(); ++i) {
				if (row[i].x > from && row[i].y < 0.5f && row[i + 1].y >= 0.5f) {
					const f32 t = (0.5f - row[i].y) / (row[i + 1].y - row[i].y);
					return row[i].x + t * (row[i + 1].x - row[i].x);
				}
			}
			return std::numeric_limits<f32>::quiet_NaN();
		}

		void UseLowBias() {
			_light->SetShadowBias(0.25f);
			_light->SetShadowNormalBias(0.0f);
		}

		void ExpectMonotonePenumbraAtEveryWidth() {
			for (i32 width : {1, 3, 5, 7}) {
				UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
				Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
				ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));

				std::vector<Vec2> row;
				f32 worstStepBack = 0.0f;
				u32 crossed = 0;
				for (i32 y = 0; y < PIXELS; ++y) {
					Row(factor, y, row);
					for (size_t i = 0; i + 1 < row.size(); ++i) {
						worstStepBack = Math::Max(worstStepBack, row[i].y - row[i + 1].y);
					}
					crossed += std::isnan(HalfShadowX(row)) ? 0u : 1u;
				}
				EXPECT_EQ(crossed, static_cast<u32>(PIXELS)) << "width " << width;
				EXPECT_LT(worstStepBack, 0.02f) << "width " << width;
			}
		}

		void ExpectNoSelfShadowAtEveryWidth() {
			for (i32 width : {1, 3, 5, 7}) {
				UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
				Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
				ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
				f32 darkest = 1.0f;
				u32 dark = 0;
				for (f32 value : factor) {
					darkest = Math::Min(darkest, value);
					dark += value < 0.97f ? 1u : 0u;
				}
				EXPECT_EQ(dark, 0u) << "width " << width << ' ' << darkest;
			}
		}
	};

	Vec3 Travel(f32 tilt, f32 heading) {
		const f32 t = tilt * Math::DEG_TO_RAD;
		const f32 h = heading * Math::DEG_TO_RAD;
		return Vec3(std::cos(h) * std::sin(t), -std::cos(t), std::sin(h) * std::sin(t));
	}

	Vec3 EdgeTravel() { return Travel(30.0f, 25.0f); }

	constexpr f32 SLAB_HEIGHT = 1.5f;
	constexpr f32 SLAB_THICKNESS = 0.05f;
	constexpr f32 SLAB_EDGE = -0.2f;

	Vec3 SlabPosition(f32 shift) { return Vec3(SLAB_EDGE - 2.0f + shift, SLAB_HEIGHT + SLAB_THICKNESS * 0.5f, 0.0f); }

	f32 EdgeShadowX() {
		const Vec3 travel = EdgeTravel();
		return SLAB_EDGE + (SLAB_HEIGHT + SLAB_THICKNESS) * travel.x / -travel.y;
	}

} // anonymous namespace

TEST_F(ShadowFilterFixture, PenumbraMonotoneAtEveryWidth) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(EdgeTravel(), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Box("Slab", SlabPosition(0.0f), Vec3(4.0f, SLAB_THICKNESS, 8.0f));
	SceneSystem::EndFrame();
	_center = Vec3(EdgeShadowX(), 0.0f, 0.0f);
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectMonotonePenumbraAtEveryWidth());
}

TEST_F(ShadowFilterFixture, LowBiasPenumbraMonotone) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(EdgeTravel(), 8.0f));
	if (IsSkipped()) {
		return;
	}
	UseLowBias();
	Box("Slab", SlabPosition(0.0f), Vec3(4.0f, SLAB_THICKNESS, 8.0f));
	SceneSystem::EndFrame();
	_center = Vec3(EdgeShadowX(), 0.0f, 0.0f);
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectMonotonePenumbraAtEveryWidth());
}

TEST_F(ShadowFilterFixture, QuarterTexelCasterMoveTracks) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(EdgeTravel(), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Handle<SceneObject> slab = Box("Slab", SlabPosition(0.0f), Vec3(4.0f, SLAB_THICKNESS, 8.0f));
	SceneSystem::EndFrame();
	_center = Vec3(EdgeShadowX(), 0.0f, 0.0f);
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	const Mat4 cascade = Cascade();
	const f32 top = SLAB_HEIGHT + SLAB_THICKNESS;
	const Vec2 a = AtlasTexel(cascade, Vec3(SLAB_EDGE, top, 0.0f));
	const Vec2 b = AtlasTexel(cascade, Vec3(SLAB_EDGE, top, 1.0f));
	const Vec2 along = (b - a).Normalized();
	const Vec2 normal(-along.y, along.x);
	const f32 texelsPerMeter = Math::Abs(Vec2::Dot(AtlasTexel(cascade, Vec3(SLAB_EDGE + 0.01f, top, 0.0f)) - a, normal)) / 0.01f;
	const f32 quarter = 0.25f / texelsPerMeter;
	const f32 slant = std::atan2(Math::Min(Math::Abs(along.x), Math::Abs(along.y)), Math::Max(Math::Abs(along.x), Math::Abs(along.y)));
	EXPECT_GT(slant * Math::RAD_TO_DEG, 10.0f);

	constexpr i32 STEPS = 8;
	f32 previousError = 1.0f;
	for (i32 width : {1, 3, 5, 7}) {
		UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
		std::vector<std::vector<f32>> crossings(STEPS + 1);
		for (i32 step = 0; step <= STEPS; ++step) {
			slab->SetLocalPosition(SlabPosition(quarter * static_cast<f32>(step)));
			SceneSystem::EndFrame();
			Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
			ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
			std::vector<Vec2> row;
			for (i32 y = 0; y < PIXELS; ++y) {
				Row(factor, y, row);
				crossings[step].push_back(HalfShadowX(row));
			}
		}

		f64 sum = 0.0;
		f64 squares = 0.0;
		f32 least = 1.0f;
		u32 measured = 0;
		u32 stalled = 0;
		for (i32 step = 0; step < STEPS; ++step) {
			for (i32 y = 0; y < PIXELS; ++y) {
				const f32 moved = (crossings[step + 1][y] - crossings[step][y]) * texelsPerMeter;
				ASSERT_FALSE(std::isnan(moved)) << "width " << width << ", row " << y;
				least = Math::Min(least, moved);
				stalled += moved < 0.05f ? 1u : 0u;
				sum += moved;
				squares += (moved - 0.25) * (moved - 0.25);
				++measured;
			}
		}
		const f32 error = static_cast<f32>(std::sqrt(squares / measured));
		EXPECT_NEAR(sum / measured, 0.25, 0.01) << "width " << width;
		EXPECT_LT(error, previousError);
		previousError = error;
		if (width == 1) {
			EXPECT_GT(stalled, measured / 4) << stalled << " of " << measured << " steps";
		}
		if (width == 7) {
			EXPECT_GT(least, 0.05f);
		}
	}
	slab->SetLocalPosition(SlabPosition(0.0f));
}

TEST_F(ShadowFilterFixture, SlantedReceiverReadsUnshadowedAtEveryWidth) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(70.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

namespace {

	u32 DarkTexels(const Vector<f32>& factor) {
		u32 dark = 0;
		for (f32 value : factor) {
			dark += value < 0.97f ? 1u : 0u;
		}
		return dark;
	}

} // anonymous namespace

TEST_F(ShadowFilterFixture, CasterBiasReachesCascades) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(70.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Box("Hugging", Vec3(0.0f, 0.06f, 0.0f), Vec3(0.4f, 0.02f, 0.4f));
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
	ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
	const u32 contact = DarkTexels(factor);
	EXPECT_GT(contact, 100u);

	_light->SetShadowCasterSlopeBias(10.0f);
	ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
	EXPECT_LT(DarkTexels(factor), contact / 4);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

TEST_F(ShadowFilterFixture, SpotCasterSlopeBiasClearsAcne) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(70.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	if (GraphicsFixtures::OnSwiftShader()) {
		GTEST_SKIP() << "SwiftShader draws no acne at a slope bias of 0";
	}
	Handle<SceneObject> owner = _light->GetOwner();
	owner->SetLocalPosition(Vec3(-3.0f, 2.0f, 0.0f));
	owner->SetLocalRotation(Quat::LookRotation(Vec3(3.0f, -2.0f, 0.0f)));
	_light->SetLightType(LightType::Spot);
	_light->SetRange(20.0f);
	_light->SetSpotAngleDeg(60.0f);
	_light->SetIntensity(12.0f);
	_light->SetCastShadows(true);
	_light->SetShadowBias(0.0f);
	_light->SetShadowNormalBias(0.0f);
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
	ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
	EXPECT_GT(DarkTexels(factor), 100u);

	_light->SetShadowCasterBias(1.0f);
	_light->SetShadowCasterSlopeBias(2.5f);
	ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
	EXPECT_EQ(DarkTexels(factor), 0u);
}

TEST_F(ShadowFilterFixture, SlantedReceiverUnshadowed) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(70.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Handle<SceneObject> owner = _light->GetOwner();
	owner->SetLocalPosition(Vec3(-3.0f, 2.0f, 0.0f));
	owner->SetLocalRotation(Quat::LookRotation(Vec3(3.0f, -2.0f, 0.0f)));
	_light->SetLightType(LightType::Spot);
	_light->SetRange(20.0f);
	_light->SetSpotAngleDeg(60.0f);
	_light->SetIntensity(12.0f);
	_light->SetCastShadows(true);
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

TEST_F(ShadowFilterFixture, LowBiasReceiverUnshadowedAtEveryWidth) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(40.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	UseLowBias();
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
}

TEST_F(ShadowFilterFixture, LowBiasDiagonalSlopeUnshadowed) {
	constexpr f32 TILT = 40.0f;
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(TILT, 0.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	UseLowBias();
	const f32 roll = std::atan(std::sin(TILT * Math::DEG_TO_RAD)) * Math::RAD_TO_DEG;
	for (f32 sign : {1.0f, -1.0f}) {
		const Quat rotation = Quat::AngleAxis(sign * roll, Vec3(1.0f, 0.0f, 0.0f));
		_ground->SetLocalRotation(rotation);
		SceneSystem::EndFrame();
		_center = Vec3::Zero();
		ASSERT_NO_FATAL_FAILURE(RenderReferences());

		const Mat4 cascade = Cascade();
		auto project = [&cascade](const Vec3& point) {
			const Vec4 clip = cascade * Vec4(point.x, point.y, point.z, 1.0f);
			return Vec3(clip.x / clip.w, clip.y / clip.w, clip.z / clip.w);
		};
		const Vec3 origin = project(Vec3::Zero());
		const Vec3 slope = Vec3::Cross(project(rotation * Vec3(1.0f, 0.0f, 0.0f)) - origin, project(rotation * Vec3(0.0f, 0.0f, 1.0f)) - origin);
		EXPECT_NEAR(Math::Abs(slope.x) / Math::Abs(slope.y), 1.0f, 0.05f);

		ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	}
}

TEST_F(ShadowFilterFixture, LowBiasSpotReceiverUnshadowed) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(40.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Handle<SceneObject> owner = _light->GetOwner();
	owner->SetLocalPosition(Vec3(-3.0f, 2.0f, 0.0f));
	owner->SetLocalRotation(Quat::LookRotation(Vec3(3.0f, -2.0f, 0.0f)));
	_light->SetLightType(LightType::Spot);
	_light->SetRange(20.0f);
	_light->SetSpotAngleDeg(60.0f);
	_light->SetIntensity(12.0f);
	_light->SetCastShadows(true);
	UseLowBias();
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

TEST_F(ShadowFilterFixture, GrazingReceiverReadsUnshadowedAtEveryWidth) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(87.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	_light->SetIntensity(10.0f);
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

TEST_F(ShadowFilterFixture, GrazingSpotReceiverUnshadowed) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(87.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	Handle<SceneObject> owner = _light->GetOwner();
	owner->SetLocalPosition(Vec3(-6.0f, 0.3f, 0.0f));
	owner->SetLocalRotation(Quat::LookRotation(Vec3(6.0f, -0.3f, 0.0f)));
	_light->SetLightType(LightType::Spot);
	_light->SetRange(20.0f);
	_light->SetSpotAngleDeg(60.0f);
	_light->SetIntensity(360.0f);
	_light->SetCastShadows(true);
	SceneSystem::EndFrame();
	_center = Vec3::Zero();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	ASSERT_NO_FATAL_FAILURE(ExpectNoSelfShadowAtEveryWidth());
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
}

TEST_F(ShadowFilterFixture, GrazingContactShadowStaysDark) {
	ASSERT_NO_FATAL_FAILURE(BuildRig(Travel(87.0f, 25.0f), 8.0f));
	if (IsSkipped()) {
		return;
	}
	_light->SetIntensity(10.0f);
	Box("Cube", Vec3(0.0f, 0.5f, 0.0f), Vec3(1.0f, 1.0f, 1.0f));
	SceneSystem::EndFrame();
	_window = 1.6f;
	_center = Vec3(0.5f, 0.0f, 0.1f);
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	UseProfile([](GraphicsProfile& profile) { profile.shadowPcfTaps = 1; });
	Vector<f32> hard{GetMemoryResource(MemTag::Graphics)};
	ASSERT_NO_FATAL_FAILURE(ShadowFactor(hard));
	u32 inside = 0;
	for (f32 value : hard) {
		inside += value < 0.01f ? 1u : 0u;
	}
	ASSERT_GT(inside, 50000u);
	for (i32 width : {3, 5, 7}) {
		UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
		Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
		ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
		f64 sum = 0.0;
		for (size_t i = 0; i < factor.size(); ++i) {
			sum += hard[i] < 0.01f ? factor[i] : 0.0f;
		}
		EXPECT_LT(sum / inside, 0.12) << "width " << width;
	}
}

TEST_F(ShadowFilterFixture, CubeShadowMeetsBase) {
	const Vec3 travel = Travel(45.0f, 25.0f);
	ASSERT_NO_FATAL_FAILURE(BuildRig(travel, 8.0f));
	if (IsSkipped()) {
		return;
	}
	Box("Cube", Vec3(0.0f, 0.5f, 0.0f), Vec3(1.0f, 1.0f, 1.0f));
	SceneSystem::EndFrame();
	_window = 1.2f;
	_center = Vec3(0.95f, 0.0f, 0.2f);
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	const f32 farEdge = 0.5f + travel.x / -travel.y;
	const Mat4 cascade = Cascade();
	const f32 groundTexel = 0.01f / (AtlasTexel(cascade, Vec3(0.51f, 0.0f, 0.2f)) - AtlasTexel(cascade, Vec3(0.5f, 0.0f, 0.2f))).Length();

	f32 firstShift = 0.0f;
	for (i32 width : {1, 3, 5, 7}) {
		UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
		Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
		ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
		f32 base = 0.0f;
		f64 shift = 0.0;
		u32 rows = 0;
		std::vector<Vec2> row;
		for (i32 y = 0; y < PIXELS; ++y) {
			const f32 z = GroundAt(0.0f, static_cast<f32>(y)).z;
			if (z < 0.05f || z > 0.35f) {
				continue;
			}
			Row(factor, y, row);
			for (const Vec2& pixel : row) {
				if (pixel.x > 0.5f && pixel.x <= 0.5f + groundTexel) {
					base = Math::Max(base, pixel.y);
				}
			}
			const f32 crossing = HalfShadowX(row, 0.9f);
			ASSERT_FALSE(std::isnan(crossing)) << "width " << width;
			shift += crossing - farEdge;
			++rows;
		}
		ASSERT_GT(rows, 50u);
		const f32 meanShift = static_cast<f32>(shift / rows) / groundTexel;
		EXPECT_LT(base, 0.5f) << "width " << width;
		EXPECT_LT(Math::Abs(meanShift), 1.0f) << "width " << width << ' ' << meanShift;
		if (width == 1) {
			firstShift = meanShift;
		}
		EXPECT_NEAR(meanShift, firstShift, 0.1f) << "width " << width;
	}
}

TEST_F(ShadowFilterFixture, NearCasterShadowsGrazingGround) {
	const Vec3 travel = Travel(76.0f, 25.0f);
	ASSERT_NO_FATAL_FAILURE(BuildRig(travel, 8.0f));
	if (IsSkipped()) {
		return;
	}
	SceneSystem::EndFrame();
	_window = 1.2f;
	_center = Vec3::Zero();
	Vector<u8> fitted{GetMemoryResource(MemTag::Graphics)};
	ASSERT_NO_FATAL_FAILURE(Render(fitted));
	CascadeFit fits[MAX_SHADOW_CASCADES];
	ASSERT_EQ(RenderSystem::GetCascadeFit(_target, {fits, std::size(fits)}), 1u);
	const f32 texel = fits[0].worldTexelSize;

	const Vec3 toLight = -travel;
	const Quat facing = Quat::LookRotation(travel);
	const Vec3 right = facing * Vec3(1.0f, 0.0f, 0.0f);
	const Vec3 up = facing * Vec3(0.0f, 1.0f, 0.0f);
	const f32 half = 8.0f * texel;
	const f32 thickness = 0.1f * texel;
	const Vec3 center = toLight * (4.0f * texel + thickness * 0.5f);
	Handle<SceneObject> slab = Box("Slab", center, Vec3(2.0f * half, 2.0f * half, thickness));
	slab->SetLocalRotation(facing);
	SceneSystem::EndFrame();
	ASSERT_NO_FATAL_FAILURE(RenderReferences());

	for (i32 width : {1, 3, 5}) {
		UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
		Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
		ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
		f64 sum = 0.0;
		u32 counted = 0;
		for (i32 y = 0; y < PIXELS; ++y) {
			for (i32 x = 0; x < PIXELS; ++x) {
				const Vec3 ground = GroundAt(static_cast<f32>(x), static_cast<f32>(y));
				const f32 above = Vec3::Dot(center - ground, toLight) / toLight.y;
				const Vec3 seen = ground + Vec3(0.0f, above, 0.0f) - center;
				if (above > 0.0f && Math::Abs(Vec3::Dot(seen, right)) < half + texel && Math::Abs(Vec3::Dot(seen, up)) < half + texel) {
					continue;
				}
				const f32 gap = Vec3::Dot(center - ground, toLight) - thickness * 0.5f;
				const Vec3 hit = ground + toLight * gap - center;
				if (gap < 2.5f * texel || gap > 5.0f * texel || Math::Abs(Vec3::Dot(hit, right)) > half - 3.0f * texel ||
					Math::Abs(Vec3::Dot(hit, up)) > half) {
					continue;
				}
				sum += factor[static_cast<size_t>(y) * PIXELS + x];
				++counted;
			}
		}
		ASSERT_GT(counted, 300u) << "width " << width;
		EXPECT_LT(sum / counted, 0.35) << "width " << width;
	}
}

TEST_F(ShadowFilterFixture, GroundBeforeLitRiserStaysLit) {
	const Vec3 travel = Travel(76.0f, 25.0f);
	ASSERT_NO_FATAL_FAILURE(BuildRig(travel, 8.0f));
	if (IsSkipped()) {
		return;
	}
	const Vec3 across = Vec3(travel.x, 0.0f, travel.z).Normalized();
	const Vec3 side = Vec3::Cross(across, Vec3::Up());
	Handle<SceneObject> riser = Box("Riser", across * 0.2f + Vec3(0.0f, 0.15f, 0.0f), Vec3(0.4f, 0.3f, 1.0f));
	riser->SetLocalRotation(Quat::FromBasis(across, Vec3::Up(), side));
	SceneSystem::EndFrame();
	_window = 0.6f;
	_center = -across * 0.15f;
	ASSERT_NO_FATAL_FAILURE(RenderReferences());
	CascadeFit fits[MAX_SHADOW_CASCADES];
	ASSERT_EQ(RenderSystem::GetCascadeFit(_target, {fits, std::size(fits)}), 1u);
	const f32 texel = fits[0].worldTexelSize;

	for (i32 width : {1, 3, 5}) {
		UseProfile([width](GraphicsProfile& profile) { profile.shadowPcfTaps = width; });
		Vector<f32> factor{GetMemoryResource(MemTag::Graphics)};
		ASSERT_NO_FATAL_FAILURE(ShadowFactor(factor));
		u32 counted = 0;
		f32 darkest = 1.0f;
		for (i32 y = 0; y < PIXELS; ++y) {
			for (i32 x = 0; x < PIXELS; ++x) {
				const Vec3 ground = GroundAt(static_cast<f32>(x), static_cast<f32>(y));
				const f32 before = Vec3::Dot(ground, across);
				if (before > -0.25f * texel || before < -8.0f * texel || Math::Abs(Vec3::Dot(ground, side)) > 0.45f) {
					continue;
				}
				darkest = Math::Min(darkest, factor[static_cast<size_t>(y) * PIXELS + x]);
				++counted;
			}
		}
		ASSERT_GT(counted, 1000u) << "width " << width;
		EXPECT_GT(darkest, 0.95f) << "width " << width;
	}
}

namespace {

	class GraphicsErrorSink : public ILogSink {
	public:
		static constexpr const char* SENTINEL = "shadow-log-gate-sentinel";

		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard<std::mutex> lock(_mutex);
			if (event.message.find(SENTINEL) != str::npos) {
				_armed = true;
				return;
			}
			if (!_armed) {
				return;
			}
			const bool vulkanWarning = event.category == "Vulkan" && event.level >= LogLevel::Warn;
			if (event.level < LogLevel::Error && !vulkanWarning) {
				return;
			}
			_messages.push_back(str(event.message));
		}
		void Flush() override {}

		bool Armed() const {
			std::lock_guard<std::mutex> lock(_mutex);
			return _armed;
		}

		str Joined() const {
			std::lock_guard<std::mutex> lock(_mutex);
			str all;
			for (const str& message : _messages) {
				all += message;
				all += '\n';
			}
			return all;
		}
	private:
		mutable std::mutex _mutex;
		std::vector<str> _messages;
		bool _armed = false;
	};

} // anonymous namespace

TEST_F(ShadowViewFixture, AShadowedFrameLogsNoGraphicsError) {
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	LogManager::SetGlobalLevel(LogLevel::Trace);
	auto sink = std::make_shared<GraphicsErrorSink>();
	LogManager::AddSink(sink);
	bool armed = false;
	for (int attempt = 0; attempt < 200 && !sink->Armed(); ++attempt) {
		SLT_LOG_INFO("Graphics", "{}", GraphicsErrorSink::SENTINEL);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	armed = sink->Armed();

	InitializeWith();
	bool available = RenderSystem::IsRenderingAvailable();
	u32 shadowLights = 0;
	u32 shadowMaps = 0;
	u32 punctualOnlyMaps = 0;
	u32 momentMaps = 0;
	if (available && _mounted) {
		Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
		if (meshAsset) {
			Handle<Scene> scene = SceneSystem::CreateScene("Shadows");
			Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
			Handle<Light> sun = BuildOccludedScene(scene, cube);
			Handle<SceneObject> mirrored = SceneSystem::CreateObject("Mirrored", scene);
			mirrored->SetLocalPosition(Vec3(-2.4f, 1.2f, 1.9f));
			mirrored->SetLocalScale(Vec3(-1.5f, 1.5f, 1.5f));
			mirrored->AddComponent<MeshRenderer>()->SetMesh(cube);
			mirrored->AddComponent<ObjectShadow>();
			Handle<SceneObject> spotObject = SceneSystem::CreateObject("Spot", scene);
			spotObject->SetLocalPosition(Vec3(-4.3f, 6.1f, 2.7f));
			spotObject->SetLocalRotation(Quat::LookRotation(Vec3(0.31f, -0.88f, -0.36f).Normalized()));
			Handle<Light> spot = spotObject->AddComponent<Light>();
			spot->SetLightType(LightType::Spot);
			spot->SetRange(40.0f);
			spot->SetIntensity(300.0f);

			Handle<SceneObject> pointObject = SceneSystem::CreateObject("Point", scene);
			pointObject->SetLocalPosition(Vec3(3.7f, 4.2f, -2.1f));
			Handle<Light> point = pointObject->AddComponent<Light>();
			point->SetLightType(LightType::Point);
			point->SetRange(35.0f);
			point->SetIntensity(300.0f);
			SceneSystem::EndFrame();
			ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
			Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
			Vec2I size{};
			for (int frame = 0; frame < 3; ++frame) {
				RenderTo(target, pixels, size);
			}
			shadowLights = RenderSystem::GetStats().shadowLights;
			shadowMaps = RenderSystem::GetStats().shadowMapsRendered;

			sun->SetCastShadows(false);
			for (int frame = 0; frame < 3; ++frame) {
				RenderTo(target, pixels, size);
			}
			punctualOnlyMaps = RenderSystem::GetStats().shadowMapsRendered;

			sun->SetCastShadows(true);
			UseProfile([](GraphicsProfile& profile) { profile.shadowFilter = ShadowFilter::Moments; });
			for (int frame = 0; frame < 3; ++frame) {
				RenderTo(target, pixels, size);
			}
			momentMaps = RenderSystem::GetStats().shadowMapsRendered;
			RenderSystem::DestroyViewTarget(target);
			SceneSystem::UnloadScene(scene);
		}
	}

	LogManager::Terminate();
	str captured = sink->Joined();
	sink.reset();
	JobSystem::Terminate();

	if (!available) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(armed);
	EXPECT_EQ(shadowLights, 3u);
	EXPECT_EQ(shadowMaps, 12u);
	EXPECT_EQ(punctualOnlyMaps, 7u);
	EXPECT_EQ(momentMaps, 12u);
	EXPECT_TRUE(captured.empty()) << captured;
}

TEST_F(CreatedShaderFixture, ResourcelessShaderDraws) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Guid shaderGuid = AssetDatabase::CreateAsset(Path("project://Blockless.hlsl"), StringHash("ShaderAsset"));
	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://Blockless.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(shaderGuid.IsValid());
	ASSERT_TRUE(materialGuid.IsValid());
	Asset* shaderAsset = AssetDatabase::LoadAssetByGuid(shaderGuid);
	ASSERT_NE(shaderAsset, nullptr);
	ShaderAsset* shader = static_cast<ShaderAsset*>(shaderAsset);
	if (shader->variants.empty()) {
		AssetDatabase::UnloadAsset(shaderAsset);
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}

	FileSystem::WriteTextFile(Path("project://Blockless.hlsl"),
							  str("#pragma shalltear_template lit\n"
								  "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
								  "\tsurface.baseColor = float3(0.0, 0.0, 0.0);\n"
								  "\tsurface.emissive = float3(0.0, 0.9, 0.0);\n"
								  "}\n"));
	ASSERT_TRUE(shader->Import(FileSystem::Resolve(Path("project://Blockless.hlsl"))));
	EXPECT_EQ(shader->GetMaterialParamLayout(), nullptr);

	Asset* materialAsset = AssetDatabase::LoadAssetByGuid(materialGuid);
	ASSERT_NE(materialAsset, nullptr);
	MaterialAsset* material = static_cast<MaterialAsset*>(materialAsset);
	material->shaderGuid = shaderGuid;
	material->shader = Handle<ShaderAsset>(shader);
	Vector<str> textureSlots{GetMemoryResource(MemTag::Asset)};
	shader->GetMaterialTextureSlots(textureSlots);
	EXPECT_TRUE(textureSlots.empty());
	material->SyncToLayout(shader->GetMaterialParamLayout(), {textureSlots.data(), textureSlots.size()});

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("Blockless");
	Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
	Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = LookForwardView(Vec3(0.0f, 0.0f, -3.0f));
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 0.0f, -3.0f);
	desc.clearColor = Color::Black();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	RGBA brightest = BrightestTexel(pixels, size);
	EXPECT_GT(brightest.g, 100u);
	EXPECT_GT(brightest.g, brightest.r * 2u);
	EXPECT_GT(brightest.g, brightest.b * 2u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(shaderAsset);
}

namespace {

	struct ShadowDelta {
		u32 darker = 0;
		u32 brighter = 0;
		u32 identical = 0;
	};

	ShadowDelta CompareFrames(const Vector<u8>& withShadow, const Vector<u8>& without, Vec2I size) {
		ShadowDelta delta;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const u32 shadowed = Luma(TexelAt(withShadow, size, x, y));
				const u32 lit = Luma(TexelAt(without, size, x, y));
				if (shadowed + 3 < lit) {
					++delta.darker;
				} else if (shadowed > lit + 3) {
					++delta.brighter;
				} else {
					++delta.identical;
				}
			}
		}
		return delta;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, SpotOccluderOnlyDarkens) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	const Vec3 axis = Vec3(0.43f, -0.72f, 0.55f).Normalized();
	Handle<Scene> scene = SceneSystem::CreateScene("SpotShadows");
	Handle<Light> spot = BuildPunctualRig(scene, cube, axis, LightType::Spot);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye = axis * 2.0f + PerpendicularTo(axis) * 8.0f;
	const Vec3 lookAt = axis * 7.5f;

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> again{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderFrom(target, eye, lookAt, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowLights, 1u);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
	EXPECT_EQ(RenderSystem::GetStats().shadowLightsDropped, 0u);

	spot->SetCastShadows(false);
	RenderFrom(target, eye, lookAt, unshadowed, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 0u);
	spot->SetCastShadows(true);
	RenderFrom(target, eye, lookAt, again, size);

	ASSERT_EQ(shadowed.size(), unshadowed.size());
	const ShadowDelta delta = CompareFrames(shadowed, unshadowed, size);
	EXPECT_GT(delta.darker, 50u);
	EXPECT_EQ(delta.brighter, 0u) << delta.brighter;
	EXPECT_GT(delta.identical, 100u);
	EXPECT_EQ(shadowed, again);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, PointOccluderDarkensAllFaces) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	const std::array<Vec3, 6> directions{
		Vec3(1.0f, 0.21f, -0.17f), Vec3(-1.0f, -0.13f, 0.24f),
		Vec3(0.19f, 1.0f, 0.23f), Vec3(-0.22f, -1.0f, 0.16f),
		Vec3(0.18f, -0.24f, 1.0f), Vec3(-0.15f, 0.2f, -1.0f)};

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	bool skipped = false;
	for (u32 i = 0; i < directions.size(); ++i) {
		const Vec3 axis = directions[i].Normalized();
		Handle<Scene> scene = SceneSystem::CreateScene("PointShadows");
		Handle<Light> point = BuildPunctualRig(scene, cube, axis, LightType::Point);
		SceneSystem::EndFrame();

		const Vec3 eye = axis * 2.0f + PerpendicularTo(axis) * 8.0f;
		const Vec3 lookAt = axis * 7.5f;
		Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		RenderFrom(target, eye, lookAt, shadowed, size);
		if (RenderSystem::GetStats().shadowLights == 0) {
			SceneSystem::UnloadScene(scene);
			skipped = true;
			break;
		}
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 6u) << "direction " << i;

		point->SetCastShadows(false);
		RenderFrom(target, eye, lookAt, unshadowed, size);
		SceneSystem::UnloadScene(scene);

		ASSERT_EQ(shadowed.size(), unshadowed.size());
		const ShadowDelta delta = CompareFrames(shadowed, unshadowed, size);
		EXPECT_GT(delta.darker, 50u);
		EXPECT_EQ(delta.brighter, 0u) << "face " << i;
		EXPECT_GT(delta.identical, 100u) << "face " << i << " changed everywhere";
	}
	RenderSystem::DestroyViewTarget(target);
	if (skipped) {
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
}

TEST_F(ShadowViewFixture, SkyViewDrawsNoCasters) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("SkyView");
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat(0.4082179f, 0.2345697f, -0.1093817f, 0.8754261f));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	for (i32 z = 0; z < 40; ++z) {
		for (i32 x = 0; x < 40; ++x) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Cube", scene);
			object->SetLocalPosition(Vec3(-40.0f + static_cast<f32>(x) * 2.0f, 0.5f, -40.0f + static_cast<f32>(z) * 2.0f));
			object->AddComponent<MeshRenderer>()->SetMesh(cube);
		}
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	const Vec3 eye(0.0f, 2.0f, 0.0f);
	auto drawCalls = [&](const Vec3& forward, bool shadows) {
		sun->SetCastShadows(shadows);
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, eye + forward);
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 1000.0f);
		desc.cameraPosition = eye;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		return UnbatchedDraws();
	};

	const Vec3 up = Vec3(0.0f, std::sin(80.0f * Math::DEG_TO_RAD), std::cos(80.0f * Math::DEG_TO_RAD));
	const u32 skyShadowed = drawCalls(up, true);
	if (RenderSystem::GetStats().shadowMapsRendered == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(skyShadowed, drawCalls(up, false));

	const Vec3 down = Vec3(0.0f, -std::sin(15.0f * Math::DEG_TO_RAD), std::cos(15.0f * Math::DEG_TO_RAD));
	const u32 groundShadowed = drawCalls(down, true);
	const u32 groundLit = drawCalls(down, false);
	EXPECT_GT(groundLit, 100u);
	EXPECT_GT(groundShadowed, groundLit + 100u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, OffscreenSunCasterStillShadows) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("OffscreenSun");
	const Vec3 travel = Vec3(0.3f, -1.0f, 0.2f).Normalized();
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::LookRotation(travel));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);

	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, -1.0f, 0.0f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);

	const Vec3 occluderCenter(0.0f, 4.0f, 0.0f);
	Handle<SceneObject> occluder = SceneSystem::CreateObject("Occluder", scene);
	occluder->SetLocalPosition(occluderCenter);
	occluder->SetLocalScale(Vec3(2.0f, 2.0f, 2.0f));
	occluder->AddComponent<MeshRenderer>()->SetMesh(cube);
	SceneSystem::EndFrame();

	const Vec3 shadowCenter = occluderCenter + travel * ((occluderCenter.y + 0.8f) / -travel.y);
	const Vec3 eye = shadowCenter + Vec3(0.0f, 1.5f, -0.3f);
	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> hidden{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderFrom(target, eye, shadowCenter, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	sun->SetCastShadows(false);
	RenderFrom(target, eye, shadowCenter, unshadowed, size);
	const u32 litDraws = RenderSystem::GetStats().drawCalls;
	occluder->SetActive(false);
	SceneSystem::EndFrame();
	RenderFrom(target, eye, shadowCenter, hidden, size);
	EXPECT_EQ(RenderSystem::GetStats().drawCalls, litDraws);

	ASSERT_EQ(shadowed.size(), unshadowed.size());
	const ShadowDelta delta = CompareFrames(shadowed, unshadowed, size);
	EXPECT_GT(delta.darker, static_cast<u32>(size.x * size.y / 2));
	EXPECT_EQ(delta.brighter, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, OffscreenLampCasterStillShadows) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	const Vec3 axis = Vec3(0.12f, -0.08f, 1.0f).Normalized();
	const f32 faceZ = axis.z * 12.0f - 4.5f;
	const Vec3 facePoint = axis * (faceZ / axis.z);
	const Vec3 eye = facePoint - Vec3(0.0f, 0.0f, 1.7f);

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	bool skipped = false;
	for (LightType type : {LightType::Spot, LightType::Point}) {
		Handle<Scene> scene = SceneSystem::CreateScene("OffscreenLamp");
		Handle<Light> lamp = BuildPunctualRig(scene, cube, axis, type);
		SceneSystem::EndFrame();

		Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		RenderFrom(target, eye, facePoint, shadowed, size);
		if (RenderSystem::GetStats().shadowLights == 0) {
			SceneSystem::UnloadScene(scene);
			skipped = true;
			break;
		}
		lamp->SetCastShadows(false);
		RenderFrom(target, eye, facePoint, unshadowed, size);
		const u32 litDraws = RenderSystem::GetStats().drawCalls;
		scene->FindObjectByName("Blocker")->SetActive(false);
		SceneSystem::EndFrame();
		Vector<u8> hidden{GetMemoryResource(MemTag::Graphics)};
		RenderFrom(target, eye, facePoint, hidden, size);
		EXPECT_EQ(RenderSystem::GetStats().drawCalls, litDraws) << static_cast<u32>(type);
		SceneSystem::UnloadScene(scene);

		ASSERT_EQ(shadowed.size(), unshadowed.size());
		const ShadowDelta delta = CompareFrames(shadowed, unshadowed, size);
		EXPECT_GT(delta.darker, static_cast<u32>(size.x * size.y / 2)) << static_cast<u32>(type);
		EXPECT_EQ(delta.brighter, 0u) << static_cast<u32>(type);
	}
	RenderSystem::DestroyViewTarget(target);
	AssetDatabase::UnloadAsset(meshAsset);
	if (skipped) {
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
}

TEST_F(ShadowViewFixture, LampCastersCulledToView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	const Vec3 axis = Vec3(0.12f, -0.08f, 1.0f).Normalized();
	const f32 faceZ = axis.z * 12.0f - 4.5f;
	const Vec3 facePoint = axis * (faceZ / axis.z);
	const Vec3 eye = facePoint - Vec3(0.0f, 0.0f, 1.7f);
	const f32 spread = 28.0f * Math::DEG_TO_RAD;
	const Vec3 beside = (axis * std::cos(spread) - PerpendicularTo(axis) * std::sin(spread)) * 10.0f;
	const Vec3 behind = axis * -10.0f;

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	auto drawCalls = [&]() {
		SceneSystem::EndFrame();
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, facePoint);
		desc.projection = Mat4::PerspectiveReverseZ(30.0f, 1.0f, 0.1f, 40.0f);
		desc.cameraPosition = eye;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		EXPECT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		return RenderSystem::GetStats().drawCalls;
	};

	bool skipped = false;
	for (LightType type : {LightType::Spot, LightType::Point}) {
		Handle<Scene> scene = SceneSystem::CreateScene("LampCulling");
		BuildPunctualRig(scene, cube, axis, type)->SetRange(25.0f);
		const u32 alone = drawCalls();
		if (RenderSystem::GetStats().shadowMapsRendered == 0) {
			SceneSystem::UnloadScene(scene);
			skipped = true;
			break;
		}
		for (const Vec3& at : {beside, behind}) {
			Handle<SceneObject> extra = SceneSystem::CreateObject("Extra", scene);
			extra->SetLocalPosition(at);
			extra->AddComponent<MeshRenderer>()->SetMesh(cube);
		}
		EXPECT_EQ(drawCalls(), alone) << static_cast<u32>(type);
		SceneSystem::UnloadScene(scene);
	}
	RenderSystem::DestroyViewTarget(target);
	AssetDatabase::UnloadAsset(meshAsset);
	if (skipped) {
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
}

namespace {

	u32 Differing(const Vector<u8>& a, const Vector<u8>& b, Vec2I size) {
		const ShadowDelta delta = CompareFrames(a, b, size);
		return delta.darker + delta.brighter;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, CasterOffDropsItsShadow) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("CasterOff");
	Handle<Light> sun = BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	Handle<MeshRenderer> occluder = scene->FindObjectByName("Occluder")->GetComponent<MeshRenderer>();
	ASSERT_TRUE(occluder.IsValid());
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notCasting{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> again{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	const u32 castingDraws = UnbatchedDraws();

	occluder->SetCastShadows(ShadowCasting::Off);
	RenderTo(target, notCasting, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_LT(UnbatchedDraws(), castingDraws);

	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);
	sun->SetCastShadows(true);
	occluder->SetCastShadows(ShadowCasting::On);
	RenderTo(target, again, size);

	const ShadowDelta dropped = CompareFrames(shadowed, notCasting, size);
	EXPECT_GT(dropped.darker, 50u);
	EXPECT_EQ(dropped.brighter, 0u);
	EXPECT_LE(Differing(notCasting, unshadowed, size), 8u);
	EXPECT_EQ(shadowed, again);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ShadowsOnlyCasterIsNotDrawn) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("ShadowsOnly");
	BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	Handle<SceneObject> occluderObject = scene->FindObjectByName("Occluder");
	Handle<MeshRenderer> occluder = occluderObject->GetComponent<MeshRenderer>();
	ASSERT_TRUE(occluder.IsValid());
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> shadowsOnly{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> removed{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	const u32 visibleDraws = UnbatchedDraws();

	occluder->SetCastShadows(ShadowCasting::ShadowsOnly);
	RenderTo(target, shadowsOnly, size);
	const u32 shadowsOnlyDraws = UnbatchedDraws();
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	occluderObject->SetActive(false);
	SceneSystem::EndFrame();
	RenderTo(target, removed, size);
	const u32 removedDraws = UnbatchedDraws();

	EXPECT_LT(shadowsOnlyDraws, visibleDraws);
	EXPECT_GT(shadowsOnlyDraws, removedDraws);
	const ShadowDelta shadow = CompareFrames(shadowsOnly, removed, size);
	EXPECT_GT(shadow.darker, 50u);
	EXPECT_EQ(shadow.brighter, 0u);
	EXPECT_GT(Differing(shadowsOnly, shadowed, size), 50u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, TwoSidedQuadShadowsFromItsBack) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* cubeAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	Asset* quadAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Quad.primitive"));
	ASSERT_NE(cubeAsset, nullptr);
	ASSERT_NE(quadAsset, nullptr);

	Handle<Scene> scene = SceneSystem::CreateScene("TwoSided");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(cubeAsset)));

	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);

	Handle<SceneObject> casterObject = SceneSystem::CreateObject("Caster", scene);
	casterObject->SetLocalPosition(Vec3(1.1f, 3.4f, -0.6f));
	casterObject->SetLocalRotation(Quat::LookRotation(sunObject->TransformDirection(Vec3::Forward()).Normalized()));
	casterObject->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
	Handle<MeshRenderer> caster = casterObject->AddComponent<MeshRenderer>();
	caster->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(quadAsset)));
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> oneSided{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> twoSided{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, oneSided, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);
	sun->SetCastShadows(true);
	caster->SetCastShadows(ShadowCasting::TwoSided);
	RenderTo(target, twoSided, size);

	EXPECT_LE(Differing(oneSided, unshadowed, size), 8u);
	const ShadowDelta delta = CompareFrames(twoSided, oneSided, size);
	EXPECT_GT(delta.darker, 50u);
	EXPECT_EQ(delta.brighter, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, NonReceiverStaysLit) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("NonReceiver");
	Handle<Light> sun = BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	Handle<MeshRenderer> ground = scene->FindObjectByName("Ground")->GetComponent<MeshRenderer>();
	ASSERT_TRUE(ground.IsValid());
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notReceiving{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	const u32 receivingDraws = RenderSystem::GetStats().drawCalls;

	ground->SetReceiveShadows(false);
	RenderTo(target, notReceiving, size);
	EXPECT_EQ(RenderSystem::GetStats().drawCalls, receivingDraws);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);

	const ShadowDelta dropped = CompareFrames(shadowed, notReceiving, size);
	EXPECT_GT(dropped.darker, 50u);
	EXPECT_EQ(dropped.brighter, 0u);
	EXPECT_LE(Differing(notReceiving, unshadowed, size), 8u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, SkinnedRendererFollowsShadowFlags) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("SkinnedFlags");
	Handle<SceneObject> groundObject = SceneSystem::CreateObject("Ground", scene);
	groundObject->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
	groundObject->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	Handle<SkinnedMeshRenderer> ground = groundObject->AddComponent<SkinnedMeshRenderer>();
	ground->SetMesh(cube);

	Handle<SceneObject> occluderObject = SceneSystem::CreateObject("Occluder", scene);
	occluderObject->SetLocalPosition(Vec3(1.1f, 3.4f, -0.6f));
	occluderObject->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
	Handle<SkinnedMeshRenderer> occluder = occluderObject->AddComponent<SkinnedMeshRenderer>();
	occluder->SetMesh(cube);

	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notCasting{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notReceiving{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> shadowsOnly{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> removed{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, shadowed, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	sun->SetCastShadows(false);
	RenderTo(target, unshadowed, size);
	sun->SetCastShadows(true);

	occluder->SetCastShadows(ShadowCasting::Off);
	RenderTo(target, notCasting, size);
	occluder->SetCastShadows(ShadowCasting::On);
	ground->SetReceiveShadows(false);
	RenderTo(target, notReceiving, size);
	ground->SetReceiveShadows(true);
	occluder->SetCastShadows(ShadowCasting::ShadowsOnly);
	RenderTo(target, shadowsOnly, size);
	occluderObject->SetActive(false);
	SceneSystem::EndFrame();
	RenderTo(target, removed, size);

	EXPECT_GT(CompareFrames(shadowed, unshadowed, size).darker, 50u);
	EXPECT_LE(Differing(notCasting, unshadowed, size), 8u);
	EXPECT_LE(Differing(notReceiving, unshadowed, size), 8u);
	const ShadowDelta shadow = CompareFrames(shadowsOnly, removed, size);
	EXPECT_GT(shadow.darker, 50u);
	EXPECT_EQ(shadow.brighter, 0u);
	EXPECT_GT(Differing(shadowsOnly, shadowed, size), 50u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, CrowdedAtlasShadowsEveryLight) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Crowded");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.3f, -2.0f, 0.7f));
	ground->SetLocalScale(Vec3(60.0f, 0.5f, 60.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);

	constexpr u32 LIGHT_COUNT = 5;
	Vector<Handle<Light>> lights{GetMemoryResource(MemTag::Graphics)};
	for (u32 i = 0; i < LIGHT_COUNT; ++i) {
		const f32 x = -14.0f + static_cast<f32>(i) * 7.0f;
		Handle<SceneObject> lightObject = SceneSystem::CreateObject("Spot", scene);
		lightObject->SetLocalPosition(Vec3(x, 7.0f, 0.4f));
		lightObject->SetLocalRotation(Quat::LookRotation(Vec3(0.06f, -1.0f, 0.09f).Normalized()));
		Handle<Light> light = lightObject->AddComponent<Light>();
		light->SetLightType(LightType::Spot);
		light->SetSpotAngleDeg(60.0f);
		light->SetRange(70.0f);
		light->SetIntensity(200.0f + static_cast<f32>(i) * 200.0f);
		lights.push_back(light);

		Handle<SceneObject> blocker = SceneSystem::CreateObject("Blocker", scene);
		blocker->SetLocalPosition(Vec3(x + 0.3f, 3.0f, 0.6f));
		blocker->SetLocalScale(Vec3(1.4f, 1.4f, 1.4f));
		blocker->AddComponent<MeshRenderer>()->SetMesh(cube);
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({160, 160});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye(1.0f, 9.0f, -21.0f);
	const Vec3 lookAt(0.0f, -1.5f, 0.5f);

	Vector<u8> all{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> withoutDimmest{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> withoutBrightest{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderFrom(target, eye, lookAt, all, size);
	GraphicsStats stats = RenderSystem::GetStats();
	if (stats.shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(stats.shadowLights, LIGHT_COUNT);
	EXPECT_EQ(stats.shadowLightsDropped, 0u);
	EXPECT_EQ(stats.shadowMapsRendered, LIGHT_COUNT);

	lights[0]->SetCastShadows(false);
	RenderFrom(target, eye, lookAt, withoutDimmest, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowLightsDropped, 0u);
	EXPECT_NE(all, withoutDimmest);
	lights[0]->SetCastShadows(true);

	lights[LIGHT_COUNT - 1]->SetCastShadows(false);
	RenderFrom(target, eye, lookAt, withoutBrightest, size);
	EXPECT_NE(all, withoutBrightest);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, FlickerKeepsDroppedLightDropped) {
	InitializeWith();
	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 1024; });
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("Flicker");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, -0.5f, 0.0f));
	ground->SetLocalScale(Vec3(40.0f, 1.0f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);

	auto addLight = [&](const Vec3& position, f32 intensity) {
		Handle<SceneObject> lightObject = SceneSystem::CreateObject("Point", scene);
		lightObject->SetLocalPosition(position);
		Handle<Light> light = lightObject->AddComponent<Light>();
		light->SetLightType(LightType::Point);
		light->SetRange(40.0f);
		light->SetIntensity(intensity);
		light->SetCastShadows(true);

		Handle<SceneObject> blocker = SceneSystem::CreateObject("Blocker", scene);
		blocker->SetLocalPosition(position - Vec3(0.0f, 1.6f, 0.0f));
		blocker->SetLocalScale(Vec3(1.2f, 1.2f, 1.2f));
		blocker->AddComponent<MeshRenderer>()->SetMesh(cube);
		return light;
	};
	addLight(Vec3(0.0f, 3.0f, 6.0f), 1200.0f);
	Handle<Light> x = addLight(Vec3(-6.0f, 3.0f, 0.0f), 330.0f);
	Handle<Light> y = addLight(Vec3(6.0f, 3.0f, 0.0f), 300.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({160, 160});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye(0.0f, 18.0f, -14.0f);
	const Vec3 lookAt(0.0f, 0.0f, 1.0f);
	Vec2I size{};
	auto frame = [&](ViewTargetId into, f32 xIntensity, f32 yIntensity, Vector<u8>& pixels) {
		x->SetIntensity(xIntensity);
		y->SetIntensity(yIntensity);
		RenderFrom(into, eye, lookAt, pixels, size);
		return RenderSystem::GetStats().shadowLightsDropped;
	};

	Vector<u8> scratch{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> xKept{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> yKept{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> fresh{GetMemoryResource(MemTag::Graphics)};
	const u32 firstDropped = frame(target, 330.0f, 300.0f, scratch);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(firstDropped, 1u);
	EXPECT_EQ(frame(target, 300.0f, 330.0f, xKept), 1u);
	EXPECT_EQ(frame(target, 300.0f, 600.0f, scratch), 1u);
	EXPECT_EQ(frame(target, 300.0f, 330.0f, yKept), 1u);
	EXPECT_NE(xKept, yKept);

	ViewTargetId other = RenderSystem::CreateViewTarget({160, 160});
	ASSERT_NE(other, INVALID_VIEW_TARGET);
	EXPECT_EQ(frame(other, 300.0f, 330.0f, fresh), 1u);
	EXPECT_EQ(fresh, yKept);

	RenderSystem::DestroyViewTarget(other);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, NearPlaneDecidesCloseCasterShadow) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Handle<Scene> scene = SceneSystem::CreateScene("NearPlane");
	Handle<SceneObject> lightObject = SceneSystem::CreateObject("Spot", scene);
	lightObject->SetLocalRotation(Quat::LookRotation(Vec3(0.0f, -1.0f, 0.001f).Normalized()));
	Handle<Light> spot = lightObject->AddComponent<Light>();
	spot->SetLightType(LightType::Spot);
	spot->SetSpotAngleDeg(100.0f);
	spot->SetRange(12.0f);
	spot->SetIntensity(400.0f);
	spot->SetCastShadows(true);

	Handle<SceneObject> receiver = SceneSystem::CreateObject("Receiver", scene);
	receiver->SetLocalPosition(Vec3(0.0f, -3.0f, 0.0f));
	receiver->SetLocalScale(Vec3(10.0f, 1.0f, 10.0f));
	receiver->AddComponent<MeshRenderer>()->SetMesh(cube);

	Handle<SceneObject> blocker = SceneSystem::CreateObject("Blocker", scene);
	blocker->SetLocalPosition(Vec3(0.0f, -0.1f, 0.0f));
	blocker->SetLocalScale(Vec3(0.08f, 0.08f, 0.08f));
	Handle<MeshRenderer> blockerRenderer = blocker->AddComponent<MeshRenderer>();
	blockerRenderer->SetMesh(cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye(0.5f, 3.0f, -5.0f);
	const Vec3 lookAt(0.0f, -2.5f, 0.0f);
	Vec2I size{};
	Vector<u8> defaultNear{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> closeNear{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notCasting{GetMemoryResource(MemTag::Graphics)};

	RenderFrom(target, eye, lookAt, defaultNear, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);

	spot->SetShadowNearPlane(0.02f);
	RenderFrom(target, eye, lookAt, closeNear, size);
	blockerRenderer->SetCastShadows(ShadowCasting::Off);
	RenderFrom(target, eye, lookAt, notCasting, size);

	EXPECT_LE(Differing(defaultNear, notCasting, size), 8u);
	const ShadowDelta delta = CompareFrames(closeNear, notCasting, size);
	EXPECT_GT(delta.darker, 200u);
	EXPECT_EQ(delta.brighter, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, TransparentReceiveSettingApplies) {
	Vector<u8> receiving{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> notReceiving{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	bool available = true;
	bool imported = true;

	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	Asset* shaderAsset = AssetDatabase::LoadAsset(Path("engine://Shaders/Lit.hlsl"));
	if (!meshAsset || !shaderAsset || static_cast<ShaderAsset*>(shaderAsset)->variants.empty()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));

	Guid materialGuid = AssetDatabase::CreateAsset(Path("project://Assets/Blended.mat"), StringHash("MaterialAsset"));
	MaterialAsset* blended = static_cast<MaterialAsset*>(AssetDatabase::LoadAssetByGuid(materialGuid));
	ASSERT_NE(blended, nullptr);
	blended->shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(shaderAsset));
	blended->blend = RHI::BlendMode::Alpha;

	Handle<Scene> scene = SceneSystem::CreateScene("TransparentReceive");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.3f, -1.0f, 0.7f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	MeshRenderer* groundRenderer = ground->AddComponent<MeshRenderer>().Get();
	groundRenderer->SetMesh(cube);
	groundRenderer->SetMaterial(0, Handle<MaterialAsset>(blended));

	Handle<SceneObject> block = SceneSystem::CreateObject("Occluder", scene);
	block->SetLocalPosition(Vec3(1.1f, 3.4f, -0.6f));
	block->SetLocalScale(Vec3(3.0f, 3.0f, 3.0f));
	block->AddComponent<MeshRenderer>()->SetMesh(cube);

	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", scene);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	sun->AddComponent<Light>()->SetIntensity(2.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	auto renderUnder = [&](bool receive, Vector<u8>& out) {
		UseProfile([receive](GraphicsProfile& profile) { profile.transparentReceiveShadows = receive; });
		RenderTo(target, out, size);
		if (RenderSystem::GetStats().shadowLights == 0) {
			imported = false;
		}
	};

	renderUnder(true, receiving);
	renderUnder(false, notReceiving);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	(void)available;
	if (!imported) {
		GTEST_SKIP();
	}
	ASSERT_EQ(receiving.size(), notReceiving.size());

	const ShadowDelta delta = CompareFrames(receiving, notReceiving, size);
	EXPECT_GT(delta.darker, 50u);
	EXPECT_EQ(delta.brighter, 0u);
	EXPECT_GT(delta.identical, 100u);
}

TEST_F(ShadowViewFixture, CascadeFitKeptWhileAsked) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("CascadeFit");
	Handle<Light> sun = BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Mat4 first;
	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), false);
	RenderSystem::RenderAll();
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(FitOf(target, first), 0u);

	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
	RenderSystem::RenderAll();
	const u32 kept = FitOf(target, first);
	EXPECT_EQ(kept, 4u) << kept << " were kept";

	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), false);
	RenderSystem::RenderAll();
	EXPECT_EQ(FitOf(target, first), 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, VisibleDepthFitsCascadesToWall) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = 120.0f;
		profile.shadowCascades = 4;
		profile.shadowFirstCascadeDistance = 8.0f;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("DepthFit");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, -1.0f, 400.0f));
	ground->SetLocalScale(Vec3(2000.0f, 1.0f, 1000.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);
	Handle<SceneObject> wall = SceneSystem::CreateObject("Wall", scene);
	wall->SetLocalPosition(Vec3(0.0f, 10.0f, 15.0f));
	wall->SetLocalScale(Vec3(400.0f, 40.0f, 1.0f));
	wall->AddComponent<MeshRenderer>()->SetMesh(cube);
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	sunObject->AddComponent<Light>()->SetIntensity(2.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	auto fitAfter = [&](u32 frames, CascadeFit* out) {
		u32 count = 0;
		for (u32 frame = 0; frame < frames; ++frame) {
			const Vec3 eye(0.0f, 2.0f, 0.0f);
			ViewDesc desc;
			desc.view = Mat4::LookAt(eye, Vec3(0.0f, 2.0f, 10.0f));
			desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 1000.0f);
			desc.cameraPosition = eye;
			desc.retainCascadeFit = true;
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			count = RenderSystem::GetCascadeFit(target, {out, MAX_SHADOW_CASCADES});
		}
		return count;
	};
	CascadeFit fixed[MAX_SHADOW_CASCADES];
	ASSERT_EQ(fitAfter(1, fixed), 4u);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_FLOAT_EQ(fixed[3].farDepth, 120.0f);

	UseProfile([](GraphicsProfile& profile) { profile.shadowCascadeFit = ShadowCascadeFit::VisibleDepth; });
	CascadeFit fitted[MAX_SHADOW_CASCADES];
	ASSERT_EQ(fitAfter(RHI::FRAMES_IN_FLIGHT + 3, fitted), 4u);
	EXPECT_FLOAT_EQ(fitted[3].farDepth, 16.0f);
	EXPECT_LT(fitted[0].worldTexelSize, fixed[0].worldTexelSize / 3.0f);

	wall->SetActive(false);
	SceneSystem::EndFrame();
	ASSERT_EQ(fitAfter(RHI::FRAMES_IN_FLIGHT + 3, fitted), 4u);
	EXPECT_FLOAT_EQ(fitted[3].farDepth, 120.0f);
	EXPECT_FLOAT_EQ(fitted[0].worldTexelSize, fixed[0].worldTexelSize);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, ViewsKeepSeparateCascadeFits) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("CascadeFitTwice");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId near = RenderSystem::CreateViewTarget({96, 96});
	ViewTargetId far = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(near, INVALID_VIEW_TARGET);
	ASSERT_NE(far, INVALID_VIEW_TARGET);

	SubmitFrom(near, Vec3(-6.0f, 11.0f, -15.0f), true);
	SubmitFrom(far, Vec3(70.0f, 40.0f, 90.0f), true);
	RenderSystem::RenderAll();
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(near);
		RenderSystem::DestroyViewTarget(far);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	Mat4 nearFit;
	Mat4 farFit;
	ASSERT_EQ(FitOf(near, nearFit), 4u);
	ASSERT_EQ(FitOf(far, farFit), 4u);
	EXPECT_NE(nearFit, farFit);

	RenderSystem::DestroyViewTarget(near);
	RenderSystem::DestroyViewTarget(far);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, CasterlessViewDropsFit) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("CascadeFitNoCaster");
	Handle<Light> sun = BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Mat4 fit;
	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
	RenderSystem::RenderAll();
	if (FitOf(target, fit) == 0u) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	sun->SetCastShadows(false);
	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
	RenderSystem::RenderAll();
	EXPECT_EQ(FitOf(target, fit), 0u);

	sun->SetCastShadows(true);
	SubmitFrom(target, Vec3(-6.0f, 11.0f, -15.0f), true);
	RenderSystem::RenderAll();
	EXPECT_EQ(FitOf(target, fit), 4u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, FrozenFitStaysPut) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("FrozenFit");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Vec3 fitEye(-6.0f, 11.0f, -15.0f);
	Mat4 frozenFirst;
	SubmitFrozen(target, fitEye, fitEye);
	RenderSystem::RenderAll();
	if (FitOf(target, frozenFirst) == 0u) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	Mat4 frozenAfterFlight;
	SubmitFrozen(target, Vec3(70.0f, 40.0f, 90.0f), fitEye);
	RenderSystem::RenderAll();
	ASSERT_EQ(FitOf(target, frozenAfterFlight), 4u);
	EXPECT_EQ(frozenFirst, frozenAfterFlight);

	Mat4 unfrozen;
	SubmitFrom(target, Vec3(70.0f, 40.0f, 90.0f), true);
	RenderSystem::RenderAll();
	ASSERT_EQ(FitOf(target, unfrozen), 4u);
	EXPECT_NE(unfrozen, frozenFirst);

	Mat4 again;
	SubmitFrozen(target, Vec3(70.0f, 40.0f, 90.0f), fitEye);
	RenderSystem::RenderAll();
	ASSERT_EQ(FitOf(target, again), 4u);
	EXPECT_EQ(again, frozenFirst);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, FreezeIsPerView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("FrozenBeside");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId frozen = RenderSystem::CreateViewTarget({96, 96});
	ViewTargetId live = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(frozen, INVALID_VIEW_TARGET);
	ASSERT_NE(live, INVALID_VIEW_TARGET);

	const Vec3 pinned(-6.0f, 11.0f, -15.0f);
	const Vec3 flown(70.0f, 40.0f, 90.0f);

	SubmitFrozen(frozen, flown, pinned);
	SubmitFrom(live, flown, true);
	RenderSystem::RenderAll();
	Mat4 frozenFit;
	Mat4 liveFit;
	if (FitOf(frozen, frozenFit) == 0u) {
		RenderSystem::DestroyViewTarget(frozen);
		RenderSystem::DestroyViewTarget(live);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	ASSERT_EQ(FitOf(live, liveFit), 4u);
	EXPECT_NE(frozenFit, liveFit);

	Mat4 aloneFit;
	SubmitFrom(live, flown, true);
	RenderSystem::RenderAll();
	ASSERT_EQ(FitOf(live, aloneFit), 4u);
	EXPECT_EQ(aloneFit, liveFit);

	RenderSystem::DestroyViewTarget(frozen);
	RenderSystem::DestroyViewTarget(live);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, HalfFitPairRefused) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("HalfFit");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Vec3 flown(70.0f, 40.0f, 90.0f);
	Mat4 unfrozen;
	SubmitFrom(target, flown, true);
	RenderSystem::RenderAll();
	if (FitOf(target, unfrozen) == 0u) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	const Mat4 halfView = Mat4::LookAt(Vec3(-6.0f, 11.0f, -15.0f), Vec3::Zero());
	ViewDesc desc;
	desc.view = Mat4::LookAt(flown, Vec3::Zero());
	desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
	desc.cameraPosition = flown;
	desc.clearColor = Color::Black();
	desc.retainCascadeFit = true;
	desc.shadowFitView = &halfView;
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	Mat4 half;
	ASSERT_EQ(FitOf(target, half), 4u);
	EXPECT_EQ(half, unfrozen);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

namespace {

	struct QuadrantDelta {
		u32 topLeft = 0;
		u32 topRight = 0;
		u32 bottomLeft = 0;
		u32 bottomRight = 0;
		u32 Total() const { return topLeft + topRight + bottomLeft + bottomRight; }
	};

	QuadrantDelta CompareQuadrants(const Vector<u8>& a, const Vector<u8>& b, Vec2I size) {
		QuadrantDelta delta;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const RGBA left = TexelAt(a, size, x, y);
				const RGBA right = TexelAt(b, size, x, y);
				if (left.r == right.r && left.g == right.g && left.b == right.b) {
					continue;
				}
				const bool top = y < size.y / 2;
				const bool leftHalf = x < size.x / 2;
				++(top ? (leftHalf ? delta.topLeft : delta.topRight)
					   : (leftHalf ? delta.bottomLeft : delta.bottomRight));
			}
		}
		return delta;
	}

} // anonymous namespace

namespace {

	struct ShadowEdge {
		u32 shadowed = 0;
		u32 core = 0;
		u32 penumbra = 0;
	};

	ShadowEdge MeasureShadowEdge(const Vector<u8>& shadowed, const Vector<u8>& lit, Vec2I size) {
		ShadowEdge edge;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const u32 bright = Luma(TexelAt(lit, size, x, y));
				const u32 dark = Luma(TexelAt(shadowed, size, x, y));
				if (bright < 60 || dark + 6 >= bright) {
					continue;
				}
				++edge.shadowed;
				const f32 ratio = static_cast<f32>(dark) / static_cast<f32>(bright);
				edge.core += ratio < 0.7f ? 1u : 0u;
				edge.penumbra += ratio > 0.3f && ratio < 0.85f ? 1u : 0u;
			}
		}
		return edge;
	}

	Handle<SceneObject> BuildHero(Handle<Scene> scene, Handle<MeshAsset> cube, const Vec3& position) {
		Handle<SceneObject> hero = SceneSystem::CreateObject("Hero", scene);
		hero->SetLocalPosition(position);
		Handle<SceneObject> body = SceneSystem::CreateObject("Body", scene, hero);
		body->SetLocalPosition(Vec3(0.0f, 0.9f, 0.0f));
		body->SetLocalScale(Vec3(0.5f, 1.8f, 0.5f));
		body->AddComponent<SkinnedMeshRenderer>()->SetMesh(cube);
		Handle<SceneObject> prop = SceneSystem::CreateObject("Prop", scene, hero);
		prop->SetLocalPosition(Vec3(0.45f, 1.0f, 0.0f));
		prop->SetLocalScale(Vec3(0.15f, 0.6f, 0.15f));
		prop->AddComponent<MeshRenderer>()->SetMesh(cube);
		hero->AddComponent<ObjectShadow>();
		return hero;
	}

	Handle<SceneObject> BuildHeroGround(Handle<Scene> scene, Handle<MeshAsset> cube) {
		Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
		ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
		ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
		ground->AddComponent<MeshRenderer>()->SetMesh(cube);
		Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
		sunObject->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
		sunObject->AddComponent<Light>()->SetIntensity(2.0f);
		return sunObject;
	}

	void RenderThirdPerson(ViewTargetId target, Vector<u8>& pixels, Vec2I& size) {
		const Vec3 eye(0.0f, 4.0f, 0.01f);
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, Vec3::Zero());
		desc.projection = Mat4::PerspectiveReverseZ(75.0f, 16.0f / 9.0f, 0.1f, 500.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	}

	void UseTicketCascades(GraphicsProfile& profile) {
		profile.shadowDistance = 135.0f;
		profile.shadowCascades = 3;
		profile.shadowFirstCascadeDistance = 17.0f;
		profile.shadowAtlasSize = 2048;
	}

	void BuildSunGround(Handle<Scene> scene, Handle<MeshAsset> cube, const Vec3& lightDirection) {
		Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
		ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
		ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
		ground->AddComponent<MeshRenderer>()->SetMesh(cube);
		Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
		sunObject->SetLocalRotation(Quat::LookRotation(lightDirection.Normalized()));
		sunObject->AddComponent<Light>()->SetIntensity(2.0f);
	}

	ViewDesc LookingAt(const Vec3& eye, const Vec3& at) {
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, at);
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 16.0f / 9.0f, 0.1f, 500.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		return desc;
	}

	void RenderLooking(ViewTargetId target, const Vec3& eye, const Vec3& at, Vector<u8>& pixels, Vec2I& size) {
		RenderSystem::SubmitView(target, LookingAt(eye, at));
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	}

	bool ShadowReachesView(const ViewDesc& desc, const Vec3& lightDirection, const AABB& bounds, f32 grow) {
		const GraphicsInternal::CullVolume volume = GraphicsInternal::BuildCasterVolume(
			desc.view, desc.projection, Vec2(-std::numeric_limits<f32>::infinity(), 135.0f), Vec4(-lightDirection.Normalized(), 0.0f), 0.0f);
		AABB grown = bounds;
		grown.Expand(grow);
		return volume.Intersects(grown);
	}

	AABB HeroBounds(const Vec3& position) {
		return AABB(position + Vec3(-0.25f, 0.0f, -0.25f), position + Vec3(0.525f, 1.8f, 0.25f));
	}

	u32 RowsWithShadowCore(const Vector<u8>& shadowed, const Vector<u8>& lit, Vec2I size) {
		u32 rows = 0;
		for (i32 y = 0; y < size.y; ++y) {
			u32 core = 0;
			for (i32 x = 0; x < size.x; ++x) {
				const u32 bright = Luma(TexelAt(lit, size, x, y));
				const u32 dark = Luma(TexelAt(shadowed, size, x, y));
				core += bright >= 60 && static_cast<f32>(dark) < 0.7f * static_cast<f32>(bright) ? 1u : 0u;
			}
			rows += core >= 4 ? 1u : 0u;
		}
		return rows;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, ObjectShadowSharpensGroupOutOfCascades) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadow");
	const Handle<Light> sun = BuildHeroGround(scene, cube)->GetComponent<Light>();
	const Handle<SceneObject> hero = BuildHero(scene, cube, Vec3::Zero());
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> sharp{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> again{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> cascaded{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderThirdPerson(target, sharp, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	RenderThirdPerson(target, again, size);
	EXPECT_EQ(sharp, again);
	hero->GetComponent<ObjectShadow>()->SetEnabled(false);
	RenderThirdPerson(target, cascaded, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	sun->SetCastShadows(false);
	RenderThirdPerson(target, lit, size);

	const ShadowEdge object = MeasureShadowEdge(sharp, lit, size);
	const ShadowEdge cascade = MeasureShadowEdge(cascaded, lit, size);
	EXPECT_GT(cascade.shadowed, 300u);
	EXPECT_GT(cascade.penumbra, 3 * object.penumbra) << cascade.penumbra << " -> " << object.penumbra;
	EXPECT_NEAR(static_cast<f32>(object.core), static_cast<f32>(cascade.core), 0.2f * static_cast<f32>(cascade.core))
		<< object.shadowed << " " << object.core << " " << object.penumbra << " -> " << cascade.shadowed << " " << cascade.core << " "
		<< cascade.penumbra;
	EXPECT_EQ(CompareFrames(sharp, lit, size).brighter, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowBudgetPicksPriorityThenNearest) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowBudget");
	BuildHeroGround(scene, cube);
	const Handle<ObjectShadow> nearShadow = BuildHero(scene, cube, Vec3(-1.5f, 0.0f, 0.0f))->GetComponent<ObjectShadow>();
	const Handle<ObjectShadow> farShadow = BuildHero(scene, cube, Vec3(2.0f, 0.0f, 1.0f))->GetComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> onlyNear{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> onlyFar{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> neither{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	farShadow->SetEnabled(false);
	RenderThirdPerson(target, onlyNear, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	nearShadow->SetEnabled(false);
	farShadow->SetEnabled(true);
	RenderThirdPerson(target, onlyFar, size);
	farShadow->SetEnabled(false);
	RenderThirdPerson(target, neither, size);
	nearShadow->SetEnabled(true);
	farShadow->SetEnabled(true);
	EXPECT_GT(Differing(onlyNear, onlyFar, size), 50u);

	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_EQ(pixels, onlyNear);
	farShadow->SetPriority(1);
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(pixels, onlyFar);

	UseProfile([](GraphicsProfile& profile) { profile.objectShadows = 2; });
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 5u);
	UseProfile([](GraphicsProfile& profile) { profile.objectShadows = 0; });
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	EXPECT_EQ(pixels, neither);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowPickSurvivesSmallMoves) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowKeep");
	BuildHeroGround(scene, cube);
	const Handle<ObjectShadow> left = BuildHero(scene, cube, Vec3(-1.5f, 0.0f, 0.0f))->GetComponent<ObjectShadow>();
	const Handle<ObjectShadow> right = BuildHero(scene, cube, Vec3(1.5f, 0.0f, 0.0f))->GetComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	const ViewTargetId reference = RenderSystem::CreateViewTarget({320, 180});
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(reference, INVALID_VIEW_TARGET);
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> onlyLeft{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> onlyRight{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> onlyRightFar{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	const Vec3 leftOfMiddle(-0.05f, 4.0f, 0.01f);
	const Vec3 rightOfMiddle(0.05f, 4.0f, 0.01f);
	const Vec3 overRight(1.0f, 4.0f, 0.01f);
	auto below = [](const Vec3& eye) { return Vec3(eye.x, 0.0f, 0.0f); };

	right->SetEnabled(false);
	RenderLooking(reference, rightOfMiddle, below(rightOfMiddle), onlyLeft, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(reference);
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	right->SetEnabled(true);
	left->SetEnabled(false);
	RenderLooking(reference, rightOfMiddle, below(rightOfMiddle), onlyRight, size);
	RenderLooking(reference, overRight, below(overRight), onlyRightFar, size);
	left->SetEnabled(true);
	EXPECT_GT(Differing(onlyLeft, onlyRight, size), 50u);

	RenderLooking(target, leftOfMiddle, below(leftOfMiddle), pixels, size);
	RenderLooking(target, rightOfMiddle, below(rightOfMiddle), pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_EQ(pixels, onlyLeft);
	RenderLooking(target, overRight, below(overRight), pixels, size);
	EXPECT_EQ(pixels, onlyRightFar);
	RenderLooking(reference, rightOfMiddle, below(rightOfMiddle), pixels, size);
	EXPECT_EQ(pixels, onlyRight);

	RenderSystem::DestroyViewTarget(reference);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowSkipsGroupOutOfView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowOutOfView");
	const Vec3 sun(0.0f, -1.0f, -0.8f);
	BuildSunGround(scene, cube, sun);
	const Vec3 behindAt(0.0f, 0.0f, -2.0f);
	const Handle<ObjectShadow> visible = BuildHero(scene, cube, Vec3(1.0f, 0.0f, 4.0f))->GetComponent<ObjectShadow>();
	const Handle<ObjectShadow> behind = BuildHero(scene, cube, behindAt)->GetComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	const Vec3 eye(0.0f, 1.7f, 0.0f);
	const Vec3 at(0.0f, 0.0f, 4.0f);
	ASSERT_FALSE(ShadowReachesView(LookingAt(eye, at), sun, HeroBounds(behindAt), 0.5f));
	const ViewTargetId reference = RenderSystem::CreateViewTarget({320, 180});
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(reference, INVALID_VIEW_TARGET);
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> onlyVisible{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> neither{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	behind->SetEnabled(false);
	RenderLooking(reference, eye, at, onlyVisible, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(reference);
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	visible->SetEnabled(false);
	RenderLooking(reference, eye, at, neither, size);
	visible->SetEnabled(true);
	behind->SetEnabled(true);
	EXPECT_GT(Differing(onlyVisible, neither, size), 50u);

	RenderLooking(target, eye, at, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_EQ(pixels, onlyVisible);

	RenderSystem::DestroyViewTarget(reference);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowKeepsGroupCastingIntoView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowCastingIn");
	BuildSunGround(scene, cube, Vec3(0.0f, -0.45f, 0.9f));
	const Handle<ObjectShadow> shadow = BuildHero(scene, cube, Vec3(0.0f, 0.0f, -0.6f))->GetComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	const Vec3 eye(0.0f, 1.7f, 0.0f);
	const Vec3 at(0.0f, 0.0f, 4.0f);
	const ViewDesc desc = LookingAt(eye, at);
	const Frustum frustum = Frustum::FromMatrix(desc.projection * desc.view);
	ASSERT_FALSE(GraphicsInternal::CullVolume(frustum).Intersects(HeroBounds(Vec3(0.0f, 0.0f, -0.6f))));
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> cascaded{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	shadow->SetEnabled(false);
	RenderLooking(target, eye, at, cascaded, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	shadow->SetEnabled(true);
	RenderLooking(target, eye, at, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_GT(Differing(pixels, cascaded, size), 500u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowCoversWholeBarShadow) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowBar");
	BuildSunGround(scene, cube, Vec3(-1.0f, -0.58f, 0.0f));
	Handle<SceneObject> bar = SceneSystem::CreateObject("Bar", scene);
	bar->SetLocalPosition(Vec3(0.0f, 2.5f, 0.0f));
	bar->SetLocalScale(Vec3(0.4f, 0.4f, 4.0f));
	const Handle<MeshRenderer> renderer = bar->AddComponent<MeshRenderer>();
	renderer->SetMesh(cube);
	const Handle<ObjectShadow> shadow = bar->AddComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	const Vec3 eye(-4.3f, 5.0f, 0.01f);
	const Vec3 at(-4.3f, 0.0f, 0.0f);
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> sharp{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> cascaded{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	RenderLooking(target, eye, at, sharp, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	shadow->SetEnabled(false);
	RenderLooking(target, eye, at, cascaded, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	renderer->SetEnabled(false);
	RenderLooking(target, eye, at, lit, size);

	const u32 objectRows = RowsWithShadowCore(sharp, lit, size);
	const u32 cascadeRows = RowsWithShadowCore(cascaded, lit, size);
	EXPECT_GT(cascadeRows, 100u);
	EXPECT_NEAR(static_cast<f32>(objectRows), static_cast<f32>(cascadeRows), 4.0f) << objectRows << " -> " << cascadeRows;
	EXPECT_EQ(CompareFrames(sharp, lit, size).brighter, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowFollowsTurnsAndMoves) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowTurn");
	const Vec3 sun(0.0f, -1.0f, 0.8f);
	BuildSunGround(scene, cube, sun);
	const Vec3 heroAt(0.0f, 0.0f, 4.0f);
	const Handle<SceneObject> hero = BuildHero(scene, cube, heroAt);
	SceneSystem::EndFrame();

	const Vec3 eye(0.0f, 1.7f, 0.0f);
	const Vec3 away(0.0f, 0.0f, -4.0f);
	ASSERT_FALSE(ShadowReachesView(LookingAt(eye, away), sun, HeroBounds(heroAt), 0.5f));
	ASSERT_TRUE(ShadowReachesView(LookingAt(eye, away), sun, HeroBounds(away), 0.0f));
	const ViewTargetId reference = RenderSystem::CreateViewTarget({320, 180});
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(reference, INVALID_VIEW_TARGET);
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> toward{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	RenderLooking(reference, eye, heroAt, toward, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(reference);
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	for (u32 frame = 0; frame < 3; ++frame) {
		RenderLooking(target, eye, away, pixels, size);
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u) << frame;
	}
	RenderLooking(target, eye, heroAt, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	EXPECT_EQ(pixels, toward);

	for (u32 frame = 0; frame < 2; ++frame) {
		RenderLooking(target, eye, away, pixels, size);
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u) << frame;
	}
	hero->SetLocalPosition(away);
	RenderLooking(target, eye, away, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);

	RenderSystem::DestroyViewTarget(reference);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, ObjectShadowRemeasuresGroupOutOfView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowRemeasure");
	BuildSunGround(scene, cube, Vec3(0.0f, -1.0f, -0.8f));
	const Handle<SceneObject> hero = BuildHero(scene, cube, Vec3(0.0f, 0.0f, -6.0f));
	SceneSystem::EndFrame();

	const Vec3 eye(0.0f, 1.7f, 0.0f);
	const Vec3 at(0.0f, 0.0f, 4.0f);
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	RenderLooking(target, eye, at, pixels, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	RenderLooking(target, eye, at, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);

	ASSERT_EQ(hero->GetChildCount(), 2u);
	hero->GetChild(1)->SetLocalPosition(Vec3(0.0f, 1.0f, 10.0f));
	u32 frames = 0;
	while (frames < 64 && RenderSystem::GetStats().shadowMapsRendered != 4u) {
		RenderLooking(target, eye, at, pixels, size);
		++frames;
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u) << frames;

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, KeptObjectShadowLastsPastViewEdge) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.objectShadows = 1;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowEdge");
	const Vec3 sun(0.2f, -1.0f, -0.3f);
	BuildSunGround(scene, cube, sun);
	const Vec3 heroAt(3.0f, 0.0f, 5.0f);
	BuildHero(scene, cube, heroAt);
	SceneSystem::EndFrame();

	const Vec3 eye(0.0f, 1.7f, 0.0f);
	auto atYaw = [&eye](f32 degrees) {
		const f32 yaw = degrees * Math::DEG_TO_RAD;
		return eye + Vec3(std::sin(yaw), -0.3f, std::cos(yaw)) * 5.0f;
	};
	auto reaches = [&](f32 degrees, f32 grow) { return ShadowReachesView(LookingAt(eye, atYaw(degrees)), sun, HeroBounds(heroAt), grow); };
	ASSERT_TRUE(reaches(0.0f, 0.0f));
	ASSERT_FALSE(reaches(-80.0f, 2.5f));
	f32 inside = 0.0f;
	f32 outside = -80.0f;
	for (u32 step = 0; step < 40; ++step) {
		const f32 middle = 0.5f * (inside + outside);
		if (reaches(middle, 0.7f)) {
			inside = middle;
		} else {
			outside = middle;
		}
	}
	const f32 edge = outside;
	ASSERT_FALSE(reaches(edge, 0.4f));
	ASSERT_TRUE(reaches(edge, 1.0f));

	const ViewTargetId fresh = RenderSystem::CreateViewTarget({320, 180});
	const ViewTargetId target = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(fresh, INVALID_VIEW_TARGET);
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};

	RenderLooking(target, eye, atYaw(0.0f), pixels, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(fresh);
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	for (u32 frame = 0; frame < 6; ++frame) {
		RenderLooking(target, eye, atYaw(frame % 2 == 0 ? edge : 0.0f), pixels, size);
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u) << frame;
	}
	RenderLooking(target, eye, atYaw(-80.0f), pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	RenderLooking(fresh, eye, atYaw(edge), pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);

	RenderSystem::DestroyViewTarget(fresh);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

TEST_F(ShadowViewFixture, NestedObjectShadowTakesSubtree) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("NestedObjectShadow");
	BuildHeroGround(scene, cube);
	const Handle<SceneObject> rider = BuildHero(scene, cube, Vec3::Zero());
	Handle<SceneObject> mount = SceneSystem::CreateObject("Mount", scene, rider);
	mount->SetLocalPosition(Vec3(-0.8f, 0.4f, 0.0f));
	mount->SetLocalScale(Vec3(0.6f, 0.8f, 1.4f));
	mount->AddComponent<MeshRenderer>()->SetMesh(cube);
	const Handle<ObjectShadow> mountShadow = mount->AddComponent<ObjectShadow>();
	SceneSystem::CreateObject("Empty", scene)->AddComponent<ObjectShadow>();
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({160, 90});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderThirdPerson(target, pixels, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 5u);
	mountShadow->SetEnabled(false);
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	mountShadow->SetEnabled(true);
	rider->GetComponent<ObjectShadow>()->SetEnabled(false);
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 4u);
	mount->GetComponent<MeshRenderer>()->SetCastShadows(ShadowCasting::Off);
	RenderThirdPerson(target, pixels, size);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

namespace {

	constexpr f32 FACETED_RADIUS = 0.5f;

	MeshAsset* MakeFacetedSphere(u32 rings) {
		MeshAsset* mesh = New<MeshAsset>(MemTag::Asset);
		const u32 segments = rings * 2;
		for (u32 ring = 0; ring <= rings; ++ring) {
			const f32 polar = static_cast<f32>(ring) / static_cast<f32>(rings) * Math::PI;
			for (u32 segment = 0; segment <= segments; ++segment) {
				const f32 azimuth = static_cast<f32>(segment) / static_cast<f32>(segments) * Math::TAU;
				const Vec3 normal(std::sin(polar) * std::sin(azimuth), std::cos(polar), std::sin(polar) * std::cos(azimuth));
				MeshVertex vertex;
				vertex.position = normal * FACETED_RADIUS;
				vertex.normal = normal;
				vertex.tangent = Vec3(std::cos(azimuth), 0.0f, -std::sin(azimuth));
				mesh->vertices.push_back(vertex);
				mesh->bounds.Encapsulate(vertex.position);
			}
		}
		const u32 stride = segments + 1;
		for (u32 ring = 0; ring < rings; ++ring) {
			for (u32 segment = 0; segment < segments; ++segment) {
				const u32 current = ring * stride + segment;
				const u32 next = current + stride;
				if (ring != 0) {
					mesh->indices.insert(mesh->indices.end(), {current, next, current + 1});
				}
				if (ring != rings - 1) {
					mesh->indices.insert(mesh->indices.end(), {current + 1, next, next + 1});
				}
			}
		}
		SubMesh whole;
		whole.indexCount = static_cast<u32>(mesh->indices.size());
		whole.bounds = mesh->bounds;
		mesh->submeshes.push_back(whole);
		mesh->NotifyLoaded();
		return mesh;
	}

	struct LitSide {
		u32 texels = 0;
		u32 shadowed = 0;
	};

	struct FacetedFrames {
		Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> unshadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> ambient{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		Mat4 inverseViewProjection;
		Vec3 eye;
		Vec3 travel;
		Vec3 lamp;
		bool fromLamp = false;
	};

	LitSide MeasureLitSide(const FacetedFrames& frames, const Vec3& center) {
		LitSide side;
		const f32 inner = FACETED_RADIUS * 0.94f;
		for (i32 y = 0; y < frames.size.y; ++y) {
			for (i32 x = 0; x < frames.size.x; ++x) {
				const f32 ndcX = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(frames.size.x) * 2.0f - 1.0f;
				const f32 ndcY = 1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(frames.size.y) * 2.0f;
				const Vec4 through = frames.inverseViewProjection * Vec4(ndcX, ndcY, 0.5f, 1.0f);
				const Vec3 ray = (Vec3(through.x, through.y, through.z) * (1.0f / through.w) - frames.eye).Normalized();
				const Vec3 offset = frames.eye - center;
				const f32 along = Vec3::Dot(offset, ray);
				const f32 discriminant = along * along - Vec3::Dot(offset, offset) + inner * inner;
				if (discriminant <= 0.0f) {
					continue;
				}
				const Vec3 normal = offset + ray * (-along - std::sqrt(discriminant));
				if (Vec3::Dot(normal, frames.fromLamp ? center + normal - frames.lamp : frames.travel) >= 0.0f) {
					continue;
				}
				const size_t texel = (static_cast<size_t>(y) * frames.size.x + x) * 4;
				f32 light = 0.0f;
				f32 received = 0.0f;
				for (size_t channel = 0; channel < 3; ++channel) {
					const f32 base = sRGBToLinear(frames.ambient[texel + channel]);
					light += sRGBToLinear(frames.unshadowed[texel + channel]) - base;
					received += sRGBToLinear(frames.shadowed[texel + channel]) - base;
				}
				if (light <= 3e-3f) {
					continue;
				}
				++side.texels;
				side.shadowed += received < 0.9f * light ? 1u : 0u;
			}
		}
		return side;
	}

} // anonymous namespace

namespace {

	class OrderRow : public RenderPass {
	public:
		std::string* log = nullptr;
		char label = '?';

		void Record(PassContext& context) override {
			(void)context;
			log->push_back(label);
		}
	};

	struct ShadowCameraStage {
		Handle<Scene> scene;
		Handle<Light> sun;
		Handle<Camera> camera;
		ViewTargetId cameraTarget = INVALID_VIEW_TARGET;
		ViewTargetId viewTarget = INVALID_VIEW_TARGET;

		bool Build(Handle<MeshAsset> cube, const char* name) {
			scene = SceneSystem::CreateScene(name);
			Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
			ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
			ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
			ground->AddComponent<MeshRenderer>()->SetMesh(cube);
			Handle<SceneObject> slab = SceneSystem::CreateObject("Slab", scene);
			slab->SetLocalPosition(Vec3(0.0f, 2.0f, 0.0f));
			slab->SetLocalScale(Vec3(2.0f, 0.4f, 2.0f));
			slab->AddComponent<MeshRenderer>()->SetMesh(cube);
			Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
			sunObject->SetLocalRotation(Quat::LookRotation(Vec3(0.3f, -1.0f, 0.2f).Normalized()));
			sun = sunObject->AddComponent<Light>();
			sun->SetIntensity(2.0f);
			const Vec3 eye(0.0f, 7.0f, -10.0f);
			Handle<SceneObject> eyeObject = SceneSystem::CreateObject("Eye", scene);
			eyeObject->SetLocalPosition(eye);
			eyeObject->SetLocalRotation(Quat::LookRotation((Vec3::Zero() - eye).Normalized()));
			camera = eyeObject->AddComponent<Camera>();
			SceneSystem::EndFrame();
			RenderSystem::SetSceneCamerasRenderToWindows(false);
			cameraTarget = RenderSystem::CreateViewTarget({320, 180});
			viewTarget = RenderSystem::CreateViewTarget({320, 180});
			return cameraTarget != INVALID_VIEW_TARGET && viewTarget != INVALID_VIEW_TARGET;
		}

		static ViewDesc View() { return LookingAt(Vec3(8.0f, 6.0f, 6.0f), Vec3::Zero()); }

		void SubmitCamera() const {
			const Handle<Camera> cameras[] = {camera};
			RenderSystem::SubmitCameras(cameraTarget, cameras);
		}

		void Render(const ViewDesc& desc) const {
			SubmitCamera();
			RenderSystem::SubmitView(viewTarget, desc);
			RenderSystem::RenderAll();
		}

		Mat4 CameraView() const { return camera->GetOwner()->GetWorldMatrix().Inverse(); }

		Mat4 CameraProjection() const { return camera->BuildProjection(320.0f / 180.0f); }

		void Release() {
			if (cameraTarget != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(cameraTarget);
			}
			if (viewTarget != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(viewTarget);
			}
			SceneSystem::UnloadScene(scene);
			RenderSystem::SetSceneCamerasRenderToWindows(true);
		}
	};

	Handle<Light> AddLamp(Handle<Scene> scene, Handle<MeshAsset> cube, const Vec3& at) {
		const Vec3 position = at + Vec3(0.0f, 5.0f, -2.0f);
		Handle<SceneObject> lampObject = SceneSystem::CreateObject("Lamp", scene);
		lampObject->SetLocalPosition(position);
		lampObject->SetLocalRotation(Quat::LookRotation((at - position).Normalized()));
		Handle<Light> lamp = lampObject->AddComponent<Light>();
		lamp->SetLightType(LightType::Spot);
		lamp->SetRange(20.0f);
		lamp->SetIntensity(400.0f);
		lamp->SetSpotAngleDeg(60.0f);
		Handle<SceneObject> blocker = SceneSystem::CreateObject("LampBlocker", scene);
		blocker->SetLocalPosition(at + Vec3(0.0f, 1.5f, -0.4f));
		blocker->SetLocalScale(Vec3(0.8f, 0.8f, 0.8f));
		blocker->AddComponent<MeshRenderer>()->SetMesh(cube);
		return lamp;
	}

	void SetHeroCasts(Handle<SceneObject> hero, ShadowCasting casting) {
		for (u32 child = 0; child < hero->GetChildCount(); ++child) {
			const Handle<SceneObject> part = hero->GetChild(child);
			if (const Handle<MeshRenderer> mesh = part->GetComponent<MeshRenderer>()) {
				mesh->SetCastShadows(casting);
			}
			if (const Handle<SkinnedMeshRenderer> skinned = part->GetComponent<SkinnedMeshRenderer>()) {
				skinned->SetCastShadows(casting);
			}
		}
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, ShadowCameraDrawsCascadesOnce) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraOnce"));

	ViewDesc desc = ShadowCameraStage::View();
	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 6u);
	EXPECT_EQ(RenderSystem::GetStats().shadowLights, 2u);
	desc.shadowCamera = stage.camera;
	for (u32 frame = 0; frame < 2; ++frame) {
		stage.Render(desc);
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u) << frame;
		EXPECT_EQ(RenderSystem::GetStats().shadowLights, 1u) << frame;
	}

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraViewMatchesFittedView) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraFitted"));

	Vector<u8> shared{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> fitted{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> own{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ViewDesc desc = ShadowCameraStage::View();
	desc.shadowCamera = stage.camera;
	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, shared, size));

	const Mat4 cameraView = stage.CameraView();
	const Mat4 cameraProjection = stage.CameraProjection();
	ViewDesc fit = ShadowCameraStage::View();
	fit.shadowFitView = &cameraView;
	fit.shadowFitProjection = &cameraProjection;
	stage.Render(fit);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 6u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, fitted, size));
	stage.Render(ShadowCameraStage::View());
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, own, size));
	stage.sun->SetCastShadows(false);
	stage.Render(fit);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size));

	const ShadowDelta cast = CompareFrames(shared, lit, size);
	EXPECT_GT(cast.darker, 200u);
	EXPECT_EQ(cast.brighter, 0u);
	EXPECT_EQ(shared, fitted);
	EXPECT_NE(own, fitted);

	stage.Release();
}

TEST_F(ShadowViewFixture, NestedViewChangesNoCameraPixel) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(cube, "ShadowCameraFrame"));
	BuildHero(stage.scene, cube, Vec3(-2.0f, 0.0f, 1.5f));
	const Handle<Light> lamp = AddLamp(stage.scene, cube, Vec3(3.0f, 0.0f, 2.0f));
	SceneSystem::EndFrame();

	Vector<u8> alone{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> again{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> nested{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	stage.SubmitCamera();
	RenderSystem::RenderAll();
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 5u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.cameraTarget, alone, size));
	stage.SubmitCamera();
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.cameraTarget, again, size));
	ASSERT_EQ(again, alone);

	ViewDesc desc = ShadowCameraStage::View();
	desc.shadowCamera = stage.camera;
	stage.Render(desc);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 7u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.cameraTarget, nested, size));
	EXPECT_EQ(nested, alone);

	stage.sun->SetCastShadows(false);
	lamp->SetCastShadows(false);
	stage.SubmitCamera();
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.cameraTarget, lit, size));
	const ShadowDelta cast = CompareFrames(alone, lit, size);
	EXPECT_GT(cast.darker, 200u);
	EXPECT_EQ(cast.brighter, 0u);

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraViewDrawsLampShadow) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(cube, "ShadowCameraLamp"));
	const Handle<Light> lamp = AddLamp(stage.scene, cube, Vec3(3.0f, 0.0f, 2.0f));
	SceneSystem::EndFrame();

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ViewDesc desc = ShadowCameraStage::View();
	desc.shadowCamera = stage.camera;
	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, shadowed, size));
	lamp->SetCastShadows(false);
	stage.Render(desc);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size));

	const ShadowDelta cast = CompareFrames(shadowed, lit, size);
	EXPECT_GT(cast.darker, 100u);
	EXPECT_EQ(cast.brighter, 0u);

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraViewDrawsCameraPicks) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(cube, "ShadowCameraPicks"));
	const Handle<SceneObject> hero = BuildHero(stage.scene, cube, Vec3(-2.0f, 0.0f, 1.5f));
	SceneSystem::EndFrame();

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ViewDesc desc = LookingAt(Vec3(1.0f, 3.5f, 5.0f), Vec3(-1.6f, 0.4f, 1.9f));
	desc.shadowCamera = stage.camera;
	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 5u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, shadowed, size));
	SetHeroCasts(hero, ShadowCasting::Off);
	stage.Render(desc);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size));

	const ShadowDelta cast = CompareFrames(shadowed, lit, size);
	EXPECT_GT(cast.darker, 100u);
	EXPECT_EQ(cast.brighter, 0u);

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraNestsViewInCameraFrame) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraOrder"));

	std::string log;
	OrderRow before;
	before.log = &log;
	before.label = 'b';
	before.point = PassPoint::BeforeShadows;
	OrderRow after;
	after.log = &log;
	after.label = 'a';
	after.point = PassPoint::AfterShadows;
	OrderRow opaque;
	opaque.log = &log;
	opaque.label = 'o';
	opaque.point = PassPoint::AfterOpaque;
	OrderRow viewed;
	viewed.log = &log;
	viewed.label = 'v';
	viewed.point = PassPoint::AfterOpaque;
	stage.camera->SetPass(0, Handle<RenderPass>(&before));
	stage.camera->SetPass(1, Handle<RenderPass>(&after));
	stage.camera->SetPass(2, Handle<RenderPass>(&opaque));
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&viewed)};
	ViewDesc desc = ShadowCameraStage::View();
	desc.passes = rows;

	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(log, "vbao");
	log.clear();
	desc.shadowCamera = stage.camera;
	stage.Render(desc);
	EXPECT_EQ(log, "bvao");

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraFallsBackWithoutCamera) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraIdle"));

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> orphaned{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ViewDesc desc = ShadowCameraStage::View();
	desc.shadowCamera = stage.camera;
	RenderSystem::SubmitView(stage.viewTarget, desc);
	RenderSystem::RenderAll();
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, shadowed, size));

	SceneSystem::Destroy(stage.camera->GetOwner());
	SceneSystem::EndFrame();
	ASSERT_FALSE(stage.camera.IsValid());
	RenderSystem::SubmitView(stage.viewTarget, desc);
	RenderSystem::RenderAll();
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, orphaned, size));
	EXPECT_EQ(orphaned, shadowed);

	stage.sun->SetCastShadows(false);
	RenderSystem::SubmitView(stage.viewTarget, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size));
	const ShadowDelta cast = CompareFrames(shadowed, lit, size);
	EXPECT_GT(cast.darker, 200u);
	EXPECT_EQ(cast.brighter, 0u);

	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraSharedByTwoViews) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraTwo"));
	const ViewTargetId second = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(second, INVALID_VIEW_TARGET);

	Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ViewDesc first = ShadowCameraStage::View();
	first.shadowCamera = stage.camera;
	ViewDesc other = LookingAt(Vec3(-8.0f, 6.0f, 6.0f), Vec3::Zero());
	other.shadowCamera = stage.camera;
	auto render = [&] {
		stage.SubmitCamera();
		RenderSystem::SubmitView(stage.viewTarget, first);
		RenderSystem::SubmitView(second, other);
		RenderSystem::RenderAll();
	};
	render();
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(second);
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(second, shadowed, size));
	stage.sun->SetCastShadows(false);
	render();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(second, lit, size));
	const ShadowDelta cast = CompareFrames(shadowed, lit, size);
	EXPECT_GT(cast.darker, 200u);
	EXPECT_EQ(cast.brighter, 0u);

	RenderSystem::DestroyViewTarget(second);
	stage.Release();
}

TEST_F(ShadowViewFixture, ShadowCameraRetainsCameraFit) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseTicketCascades);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), "ShadowCameraFit"));
	const ViewTargetId reference = RenderSystem::CreateViewTarget({320, 180});
	ASSERT_NE(reference, INVALID_VIEW_TARGET);

	const Mat4 cameraView = stage.CameraView();
	const Mat4 cameraProjection = stage.CameraProjection();
	ViewDesc desc = ShadowCameraStage::View();
	desc.shadowCamera = stage.camera;
	desc.retainCascadeFit = true;
	ViewDesc fit = ShadowCameraStage::View();
	fit.retainCascadeFit = true;
	fit.shadowFitView = &cameraView;
	fit.shadowFitProjection = &cameraProjection;
	stage.SubmitCamera();
	RenderSystem::SubmitView(stage.viewTarget, desc);
	RenderSystem::SubmitView(reference, fit);
	RenderSystem::RenderAll();

	CascadeFit shared[MAX_SHADOW_CASCADES];
	CascadeFit fitted[MAX_SHADOW_CASCADES];
	const u32 sharedCount = RenderSystem::GetCascadeFit(stage.viewTarget, {shared, std::size(shared)});
	const u32 fittedCount = RenderSystem::GetCascadeFit(reference, {fitted, std::size(fitted)});
	if (fittedCount == 0) {
		RenderSystem::DestroyViewTarget(reference);
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	ASSERT_EQ(fittedCount, 3u);
	ASSERT_EQ(sharedCount, fittedCount);
	for (u32 cascade = 0; cascade < sharedCount; ++cascade) {
		EXPECT_EQ(shared[cascade].viewProjection, fitted[cascade].viewProjection) << cascade;
		EXPECT_EQ(shared[cascade].farDepth, fitted[cascade].farDepth) << cascade;
		EXPECT_EQ(shared[cascade].worldTexelSize, fitted[cascade].worldTexelSize) << cascade;
	}

	RenderSystem::DestroyViewTarget(reference);
	stage.Release();
}

namespace {

	class WarningSink : public ILogSink {
	public:
		static constexpr std::string_view Sentinel = "shadow-camera-warning-sentinel";

		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard lock(_mutex);
			if (event.message.find(Sentinel) != str::npos) {
				_armed = true;
				return;
			}
			if (_armed && event.level >= LogLevel::Warn) {
				_messages += event.message;
				_messages += '\n';
			}
		}
		void Flush() override {}

		bool Armed() const {
			std::lock_guard lock(_mutex);
			return _armed;
		}
		str Messages() const {
			std::lock_guard lock(_mutex);
			return _messages;
		}
	private:
		mutable std::mutex _mutex;
		str _messages;
		bool _armed = false;
	};

	struct IsolatedRun {
		bool read = false;
		u32 shadowLights = 0;
		ShadowDelta named{};
		ShadowDelta cast{};
	};

	IsolatedRun RenderIsolatedPreview(Handle<MeshAsset> cube) {
		IsolatedRun run;
		ShadowCameraStage stage;
		if (!stage.Build(cube, "ShadowCameraWorld")) {
			stage.Release();
			return run;
		}
		Handle<Scene> preview = SceneSystem::CreateIsolatedScene("Preview");
		Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", preview);
		ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
		ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
		ground->AddComponent<MeshRenderer>()->SetMesh(cube);
		Handle<SceneObject> slab = SceneSystem::CreateObject("Slab", preview);
		slab->SetLocalPosition(Vec3(-2.0f, 2.0f, 2.0f));
		slab->SetLocalScale(Vec3(2.0f, 0.4f, 2.0f));
		slab->AddComponent<MeshRenderer>()->SetMesh(cube);
		Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", preview);
		sunObject->SetLocalRotation(Quat::LookRotation(Vec3(-0.2f, -1.0f, 0.3f).Normalized()));
		Handle<Light> sun = sunObject->AddComponent<Light>();
		sun->SetIntensity(2.0f);
		SceneSystem::EndFrame();

		Vector<u8> plain{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> shared{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		const Handle<Scene> only[] = {preview};
		ViewDesc desc = ShadowCameraStage::View();
		desc.scenes = {only, 1};
		stage.Render(desc);
		run.read = RenderSystem::ReadbackViewTarget(stage.viewTarget, plain, size);
		desc.shadowCamera = stage.camera;
		stage.Render(desc);
		run.shadowLights = RenderSystem::GetStats().shadowLights;
		run.read = RenderSystem::ReadbackViewTarget(stage.viewTarget, shared, size) && run.read;
		sun->SetCastShadows(false);
		stage.Render(desc);
		run.read = RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size) && run.read;
		if (run.read) {
			run.named = CompareFrames(shared, plain, size);
			run.cast = CompareFrames(shared, lit, size);
		}
		SceneSystem::UnloadScene(preview);
		stage.Release();
		return run;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, ShadowCameraIgnoredForIsolatedScenes) {
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	LogManager::SetGlobalLevel(LogLevel::Trace);
	auto sink = std::make_shared<WarningSink>();
	LogManager::AddSink(sink);
	for (int attempt = 0; attempt < 200 && !sink->Armed(); ++attempt) {
		SLT_LOG_INFO("Graphics", "{}", WarningSink::Sentinel);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	const bool armed = sink->Armed();

	InitializeWith();
	const bool available = RenderSystem::IsRenderingAvailable() && _mounted;
	IsolatedRun run;
	if (available) {
		UseProfile(UseTicketCascades);
		if (Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"))) {
			run = RenderIsolatedPreview(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
		}
	}

	LogManager::Terminate();
	const str captured = sink->Messages();
	sink.reset();
	JobSystem::Terminate();

	if (!available) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(armed);
	ASSERT_TRUE(run.read);
	EXPECT_NE(captured.find("shadowCamera set on a view of isolated scenes"), str::npos) << captured;
	EXPECT_EQ(run.shadowLights, 2u);
	EXPECT_EQ(run.named.darker, 0u);
	EXPECT_EQ(run.named.brighter, 0u);
	EXPECT_GT(run.cast.darker, 200u);
	EXPECT_EQ(run.cast.brighter, 0u);
}

TEST_F(ShadowViewFixture, ObjectShadowNormalOffsetLightsGrazingFacets) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		UseTicketCascades(profile);
		profile.shadowAtlasSize = 4096;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	MeshAsset* faceted = MakeFacetedSphere(8);
	Handle<Scene> scene = SceneSystem::CreateScene("ObjectShadowOffset");
	const Handle<SceneObject> sunObject = BuildHeroGround(scene, cube);
	const Handle<Light> sun = sunObject->GetComponent<Light>();

	FacetedFrames frames;
	frames.travel = sunObject->TransformDirection(Vec3::Forward()).Normalized();
	const Vec3 side = Vec3::Cross(frames.travel, Vec3::Up()).Normalized();
	const Vec3 over = Vec3::Cross(side, frames.travel).Normalized();
	const Vec3 middle(0.0f, 1.5f, 0.0f);
	const Vec3 centers[2] = {middle - side * 0.9f, middle + side * 0.9f};
	Handle<ObjectShadow> shadows[2];
	for (u32 i = 0; i < 2; ++i) {
		Handle<SceneObject> hero = SceneSystem::CreateObject("Hero", scene);
		hero->SetLocalPosition(centers[i]);
		hero->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(faceted));
		shadows[i] = hero->AddComponent<ObjectShadow>();
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({640, 320});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	frames.eye = middle + (over - frames.travel * 0.35f).Normalized() * 4.0f;
	const Mat4 view = Mat4::LookAt(frames.eye, middle);
	const Mat4 projection = Mat4::PerspectiveReverseZ(30.0f, 2.0f, 0.1f, 500.0f);
	frames.inverseViewProjection = (projection * view).Inverse();
	auto render = [&](Vector<u8>& pixels) {
		ViewDesc desc;
		desc.view = view;
		desc.projection = projection;
		desc.cameraPosition = frames.eye;
		desc.clearColor = Color::Black();
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, frames.size));
	};
	auto release = [&] {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
		faceted->NotifyUnloaded();
		Delete(faceted);
		AssetDatabase::UnloadAsset(meshAsset);
	};

	sun->SetCastShadows(false);
	ASSERT_NO_FATAL_FAILURE(render(frames.unshadowed));
	const f32 intensity = sun->GetIntensity();
	sun->SetIntensity(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.ambient));
	sun->SetIntensity(intensity);
	sun->SetCastShadows(true);

	constexpr f32 OFFSET = 0.02f;
	shadows[1]->SetNormalOffset(OFFSET);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	if (RenderSystem::GetStats().shadowLights == 0) {
		release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 5u);
	const LitSide bare = MeasureLitSide(frames, centers[0]);
	const LitSide offset = MeasureLitSide(frames, centers[1]);
	EXPECT_GT(bare.texels, 4000u);
	EXPECT_GT(offset.texels, 4000u);
	EXPECT_GT(bare.shadowed, 200u);
	EXPECT_LT(offset.shadowed * 20, bare.shadowed) << offset.shadowed << " -> " << bare.shadowed;
	const Vector<u8> firstOffset = frames.shadowed;

	shadows[0]->SetNormalOffset(OFFSET);
	shadows[1]->SetNormalOffset(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide swappedOffset = MeasureLitSide(frames, centers[0]);
	const LitSide swappedBare = MeasureLitSide(frames, centers[1]);
	EXPECT_GT(swappedBare.shadowed, 200u);
	EXPECT_LT(swappedOffset.shadowed * 20, swappedBare.shadowed) << swappedOffset.shadowed << " -> " << swappedBare.shadowed;

	shadows[0]->SetNormalOffset(-1.0f);
	shadows[1]->SetNormalOffset(OFFSET);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	EXPECT_EQ(frames.shadowed, firstOffset);

	UseProfile([](GraphicsProfile& profile) { profile.objectShadowResolution = 512; });
	shadows[0]->SetNormalOffset(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide coarseBare = MeasureLitSide(frames, centers[0]);
	const LitSide coarseOffset = MeasureLitSide(frames, centers[1]);
	EXPECT_GT(coarseBare.shadowed, 200u);
	EXPECT_LT(coarseOffset.shadowed * 20, coarseBare.shadowed) << coarseOffset.shadowed << " -> " << coarseBare.shadowed;

	release();
}

namespace {

	void AimAtTerminator(FacetedFrames& frames, const Vec3& center, Mat4& view, Mat4& projection) {
		const Vec3 travel = frames.fromLamp ? (center - frames.lamp).Normalized() : frames.travel;
		const Vec3 side = Vec3::Cross(travel, Vec3::Up()).Normalized();
		frames.eye = center + (side - travel * 0.35f).Normalized() * 2.5f;
		view = Mat4::LookAt(frames.eye, center);
		projection = Mat4::PerspectiveReverseZ(30.0f, 1.0f, 0.1f, 500.0f);
		frames.inverseViewProjection = (projection * view).Inverse();
	}

	void RenderFacets(ViewTargetId target, const FacetedFrames& frames, const Mat4& view, const Mat4& projection, Vector<u8>& pixels,
					  Vec2I& size) {
		ViewDesc desc;
		desc.view = view;
		desc.projection = projection;
		desc.cameraPosition = frames.eye;
		desc.clearColor = Color::Black();
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	}

	Handle<Light> AddFacetLamp(Handle<Scene> scene, LightType type, const Vec3& position, const Vec3& target) {
		Handle<SceneObject> lampObject = SceneSystem::CreateObject("Lamp", scene);
		lampObject->SetLocalPosition(position);
		lampObject->SetLocalRotation(Quat::LookRotation((target - position).Normalized()));
		Handle<Light> lamp = lampObject->AddComponent<Light>();
		lamp->SetLightType(type);
		lamp->SetSpotAngleDeg(90.0f);
		lamp->SetInnerSpotAngleDeg(80.0f);
		lamp->SetRange(10.0f);
		lamp->SetIntensity(3.0f);
		lamp->SetCastShadows(true);
		return lamp;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, SpotNormalOffsetLightsGrazingFacets) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 2048; });
	MeshAsset* faceted = MakeFacetedSphere(8);
	Handle<Scene> scene = SceneSystem::CreateScene("SpotNormalOffset");
	const Vec3 center(0.0f, 1.5f, 0.0f);
	Handle<SceneObject> ball = SceneSystem::CreateObject("Ball", scene);
	ball->SetLocalPosition(center);
	ball->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(faceted));
	FacetedFrames frames;
	frames.fromLamp = true;
	frames.lamp = center + Vec3(-0.5f, 0.8f, -0.7f);
	const Handle<Light> lamp = AddFacetLamp(scene, LightType::Spot, frames.lamp, center);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({320, 320});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Mat4 view;
	Mat4 projection;
	AimAtTerminator(frames, center, view, projection);
	auto render = [&](Vector<u8>& pixels) { RenderFacets(target, frames, view, projection, pixels, frames.size); };
	auto release = [&] {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
		faceted->NotifyUnloaded();
		Delete(faceted);
	};

	lamp->SetCastShadows(false);
	ASSERT_NO_FATAL_FAILURE(render(frames.unshadowed));
	lamp->SetIntensity(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.ambient));
	lamp->SetIntensity(3.0f);
	lamp->SetCastShadows(true);

	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	if (RenderSystem::GetStats().shadowLights == 0) {
		release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
	const LitSide bare = MeasureLitSide(frames, center);
	const Vector<u8> bareFrame = frames.shadowed;

	constexpr f32 OFFSET = 0.02f;
	lamp->SetShadowNormalOffset(OFFSET);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide offset = MeasureLitSide(frames, center);
	EXPECT_GT(bare.texels, 4000u);
	EXPECT_GT(bare.shadowed, 200u);
	EXPECT_LT(offset.shadowed * 20, bare.shadowed) << offset.shadowed << " -> " << bare.shadowed;

	lamp->SetShadowNormalOffset(-1.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	EXPECT_EQ(frames.shadowed, bareFrame);

	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 1024; });
	lamp->SetShadowNormalOffset(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide coarseBare = MeasureLitSide(frames, center);
	lamp->SetShadowNormalOffset(OFFSET);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide coarseOffset = MeasureLitSide(frames, center);
	EXPECT_GT(coarseBare.shadowed, 200u);
	EXPECT_LT(coarseOffset.shadowed * 20, coarseBare.shadowed) << coarseOffset.shadowed << " -> " << coarseBare.shadowed;

	release();
}

TEST_F(ShadowViewFixture, PointNormalOffsetLightsGrazingFacets) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 4096; });
	MeshAsset* faceted = MakeFacetedSphere(8);
	Handle<Scene> scene = SceneSystem::CreateScene("PointNormalOffset");
	FacetedFrames frames;
	frames.fromLamp = true;
	frames.lamp = Vec3(0.0f, 2.0f, 0.0f);
	const Vec3 center = frames.lamp + Vec3(0.0f, 0.0f, 1.2f);
	Handle<SceneObject> ball = SceneSystem::CreateObject("Ball", scene);
	ball->SetLocalPosition(center);
	ball->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(faceted));
	const Handle<Light> lamp = AddFacetLamp(scene, LightType::Point, frames.lamp, center);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({320, 320});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Mat4 view;
	Mat4 projection;
	AimAtTerminator(frames, center, view, projection);
	auto render = [&](Vector<u8>& pixels) { RenderFacets(target, frames, view, projection, pixels, frames.size); };
	auto release = [&] {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
		faceted->NotifyUnloaded();
		Delete(faceted);
	};

	lamp->SetCastShadows(false);
	ASSERT_NO_FATAL_FAILURE(render(frames.unshadowed));
	lamp->SetIntensity(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.ambient));
	lamp->SetIntensity(3.0f);
	lamp->SetCastShadows(true);

	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	if (RenderSystem::GetStats().shadowLights == 0) {
		release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 6u);
	const LitSide bare = MeasureLitSide(frames, center);
	lamp->SetShadowNormalOffset(0.02f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	const LitSide offset = MeasureLitSide(frames, center);
	EXPECT_GT(bare.texels, 4000u);
	EXPECT_GT(bare.shadowed, 60u);
	EXPECT_LT(offset.shadowed * 20, bare.shadowed) << offset.shadowed << " -> " << bare.shadowed;

	release();
}

namespace {

	struct FloorMask {
		Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	};

	void MaskFloor(const Vector<u8>& unshadowed, const Vector<u8>& ambient, const Vector<u8>& shadowed, FloorMask& out) {
		const size_t count = unshadowed.size() / 4;
		out.shadowed.assign(count, 0);
		out.lit.assign(count, 0);
		for (size_t i = 0; i < count; ++i) {
			f32 light = 0.0f;
			f32 received = 0.0f;
			for (size_t channel = 0; channel < 3; ++channel) {
				const f32 base = sRGBToLinear(ambient[i * 4 + channel]);
				light += sRGBToLinear(unshadowed[i * 4 + channel]) - base;
				received += sRGBToLinear(shadowed[i * 4 + channel]) - base;
			}
			out.lit[i] = light > 0.03f ? 1 : 0;
			out.shadowed[i] = received < 0.5f * light ? 1 : 0;
		}
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, PointOffsetShadowMatchesSpotAcrossSeam) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) { profile.shadowAtlasSize = 4096; });
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("PointSeam");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, 0.9f, 0.0f));
	ground->SetLocalScale(Vec3(4.0f, 0.2f, 4.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);
	Handle<SceneObject> shelf = SceneSystem::CreateObject("Shelf", scene);
	shelf->SetLocalPosition(Vec3(0.1035f, 1.1f, 0.03f));
	shelf->SetLocalScale(Vec3(0.107f, 0.01f, 0.18f));
	shelf->AddComponent<MeshRenderer>()->SetMesh(cube);
	const Vec3 lampPosition(0.0f, 1.25f, 0.0f);
	const Handle<Light> lamp = AddFacetLamp(scene, LightType::Point, lampPosition, Vec3(0.25f, 1.0f, 0.05f));
	lamp->SetShadowBias(0.0f);
	lamp->SetShadowNormalBias(0.0f);
	lamp->SetShadowNormalOffset(0.05f);
	lamp->SetShadowNearPlane(0.02f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({320, 320});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	FacetedFrames frames;
	frames.eye = Vec3(0.25f, 1.6f, -0.12f);
	const Mat4 view = Mat4::LookAt(frames.eye, Vec3(0.25f, 1.0f, 0.05f));
	const Mat4 projection = Mat4::PerspectiveReverseZ(50.0f, 1.0f, 0.05f, 50.0f);
	frames.inverseViewProjection = (projection * view).Inverse();
	auto render = [&](Vector<u8>& pixels) { RenderFacets(target, frames, view, projection, pixels, frames.size); };
	auto release = [&] {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
		AssetDatabase::UnloadAsset(meshAsset);
	};

	FloorMask masks[2];
	for (u32 i = 0; i < 2; ++i) {
		lamp->SetLightType(i == 0 ? LightType::Point : LightType::Spot);
		lamp->SetCastShadows(false);
		ASSERT_NO_FATAL_FAILURE(render(frames.unshadowed));
		lamp->SetIntensity(0.0f);
		ASSERT_NO_FATAL_FAILURE(render(frames.ambient));
		lamp->SetIntensity(3.0f);
		lamp->SetCastShadows(true);
		ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
		if (RenderSystem::GetStats().shadowLights == 0) {
			release();
			GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
		}
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, i == 0 ? 6u : 1u);
		MaskFloor(frames.unshadowed, frames.ambient, frames.shadowed, masks[i]);
	}

	u32 compared = 0;
	u32 shadowed = 0;
	u32 differing = 0;
	for (i32 y = 3; y < frames.size.y - 3; ++y) {
		for (i32 x = 3; x < frames.size.x - 3; ++x) {
			const f32 ndcX = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(frames.size.x) * 2.0f - 1.0f;
			const f32 ndcY = 1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(frames.size.y) * 2.0f;
			const Vec4 through = frames.inverseViewProjection * Vec4(ndcX, ndcY, 0.5f, 1.0f);
			const Vec3 ray = Vec3(through.x, through.y, through.z) * (1.0f / through.w) - frames.eye;
			const Vec3 floor = frames.eye + ray * ((1.0f - frames.eye.y) / ray.y);
			if (floor.x < 0.18f || floor.x > 0.32f || floor.z < -0.15f || floor.z > 0.25f) {
				continue;
			}
			bool edge = false;
			for (i32 dy = -3; dy <= 3 && !edge; ++dy) {
				for (i32 dx = -3; dx <= 3 && !edge; ++dx) {
					const size_t near = static_cast<size_t>(y + dy) * frames.size.x + (x + dx);
					edge = masks[1].shadowed[near] != masks[1].shadowed[static_cast<size_t>(y) * frames.size.x + x];
				}
			}
			const size_t at = static_cast<size_t>(y) * frames.size.x + x;
			if (edge || !masks[0].lit[at] || !masks[1].lit[at]) {
				continue;
			}
			++compared;
			shadowed += masks[1].shadowed[at];
			differing += masks[0].shadowed[at] != masks[1].shadowed[at] ? 1u : 0u;
		}
	}
	EXPECT_GT(compared, 4000u);
	EXPECT_GT(shadowed, 1000u);
	EXPECT_GT(compared - shadowed, 1000u);
	EXPECT_LE(differing, 20u);

	release();
}

TEST_F(ShadowViewFixture, SunNormalOffsetLightsGrazingFacets) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = 8.0f;
		profile.shadowCascades = 1;
		profile.shadowAtlasSize = 4096;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	MeshAsset* faceted = MakeFacetedSphere(8);
	Handle<Scene> scene = SceneSystem::CreateScene("SunNormalOffset");
	const Handle<SceneObject> sunObject = BuildHeroGround(scene, cube);
	const Handle<Light> sun = sunObject->GetComponent<Light>();

	FacetedFrames frames;
	frames.travel = sunObject->TransformDirection(Vec3::Forward()).Normalized();
	const Vec3 side = Vec3::Cross(frames.travel, Vec3::Up()).Normalized();
	const Vec3 over = Vec3::Cross(side, frames.travel).Normalized();
	const Vec3 middle(0.0f, 1.5f, 0.0f);
	const Vec3 centers[2] = {middle - side * 0.9f, middle + side * 0.9f};
	for (u32 i = 0; i < 2; ++i) {
		Handle<SceneObject> ball = SceneSystem::CreateObject("Ball", scene);
		ball->SetLocalPosition(centers[i]);
		ball->AddComponent<MeshRenderer>()->SetMesh(Handle<MeshAsset>(faceted));
		if (i == 1) {
			ball->AddComponent<ObjectShadow>();
		}
	}
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({640, 320});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	frames.eye = middle + (over - frames.travel * 0.35f).Normalized() * 4.0f;
	const Mat4 view = Mat4::LookAt(frames.eye, middle);
	const Mat4 projection = Mat4::PerspectiveReverseZ(30.0f, 2.0f, 0.1f, 500.0f);
	frames.inverseViewProjection = (projection * view).Inverse();
	auto render = [&](Vector<u8>& pixels) { RenderFacets(target, frames, view, projection, pixels, frames.size); };
	auto release = [&] {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		SceneSystem::EndFrame();
		faceted->NotifyUnloaded();
		Delete(faceted);
		AssetDatabase::UnloadAsset(meshAsset);
	};

	sun->SetCastShadows(false);
	ASSERT_NO_FATAL_FAILURE(render(frames.unshadowed));
	const f32 intensity = sun->GetIntensity();
	sun->SetIntensity(0.0f);
	ASSERT_NO_FATAL_FAILURE(render(frames.ambient));
	sun->SetIntensity(intensity);
	sun->SetCastShadows(true);

	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	if (RenderSystem::GetStats().shadowLights == 0) {
		release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 2u);
	LitSide bare[2];
	LitSide offset[2];
	for (u32 i = 0; i < 2; ++i) {
		bare[i] = MeasureLitSide(frames, centers[i]);
	}
	sun->SetShadowNormalOffset(0.02f);
	ASSERT_NO_FATAL_FAILURE(render(frames.shadowed));
	for (u32 i = 0; i < 2; ++i) {
		offset[i] = MeasureLitSide(frames, centers[i]);
		EXPECT_GT(bare[i].texels, 4000u) << i;
		EXPECT_GT(bare[i].shadowed, 200u) << i;
		EXPECT_LT(offset[i].shadowed * 20, bare[i].shadowed) << i << ": " << offset[i].shadowed << " -> " << bare[i].shadowed;
	}

	release();
}

TEST_F(ShadowViewFixture, MomentShadowEdgeMovesWithinTexel) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = 20.0f;
		profile.shadowCascades = 1;
		profile.shadowAtlasSize = 512;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("MomentEdge");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
	ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
	ground->AddComponent<MeshRenderer>()->SetMesh(cube);
	Handle<SceneObject> block = SceneSystem::CreateObject("Block", scene);
	block->SetLocalPosition(Vec3(0.0f, 0.5f, 0.0f));
	Handle<MeshRenderer> blockRenderer = block->AddComponent<MeshRenderer>();
	blockRenderer->SetMesh(cube);
	blockRenderer->SetCastShadows(ShadowCasting::ShadowsOnly);
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::LookRotation(Vec3(0.0f, -0.8f, 0.6f).Normalized()));
	Handle<Light> sun = sunObject->AddComponent<Light>();
	sun->SetIntensity(2.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({256, 256});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const Vec3 eye(0.0f, 5.0f, -1.0f);
	const Vec3 lookAt(0.0f, 0.0f, 0.8f);
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	sun->SetCastShadows(false);
	RenderFrom(target, eye, lookAt, lit, size);
	sun->SetCastShadows(true);
	ViewDesc desc;
	desc.view = Mat4::LookAt(eye, lookAt);
	desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
	desc.cameraPosition = eye;
	desc.clearColor = Color::Black();
	desc.retainCascadeFit = true;
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	CascadeFit fits[MAX_SHADOW_CASCADES];
	if (RenderSystem::GetCascadeFit(target, {fits, std::size(fits)}) != 1u) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	const f32 texel = fits[0].worldTexelSize;

	auto unchangedSteps = [&](Vector<u8>& first) {
		u32 unchanged = 0;
		Vector<u8> previous{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> current{GetMemoryResource(MemTag::Graphics)};
		for (u32 step = 0; step <= 4; ++step) {
			block->SetLocalPosition(Vec3(static_cast<f32>(step) * 0.25f * texel, 0.5f, 0.0f));
			SceneSystem::EndFrame();
			RenderFrom(target, eye, lookAt, current, size);
			if (step == 0) {
				first = current;
			} else if (current == previous) {
				++unchanged;
			}
			previous = current;
		}
		return unchanged;
	};
	Vector<u8> pcf{GetMemoryResource(MemTag::Graphics)};
	EXPECT_GE(unchangedSteps(pcf), 2u);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);

	UseProfile([](GraphicsProfile& profile) { profile.shadowFilter = ShadowFilter::Moments; });
	Vector<u8> moments{GetMemoryResource(MemTag::Graphics)};
	EXPECT_EQ(unchangedSteps(moments), 0u);
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 1u);
	const ShadowDelta shadow = CompareFrames(moments, lit, size);
	EXPECT_GT(shadow.darker, 300u);
	EXPECT_EQ(shadow.brighter, 0u);
	const f32 pcfCore = static_cast<f32>(MeasureShadowEdge(pcf, lit, size).core);
	EXPECT_NEAR(static_cast<f32>(MeasureShadowEdge(moments, lit, size).core), pcfCore, 0.1f * pcfCore);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
}

namespace {

	class BufferCaster : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(BufferCaster, ProceduralRenderer)
		SLT_END_REFLECT()

		Handle<MaterialAsset> material;
		Vector<RHI::BufferHandle> reads{GetMemoryResource(MemTag::Scene)};
		u32 shadowRecorded = 0;

		void Declare(ProceduralPlan& plan) override {
			const Vec3 center = GetOwner()->GetWorldPosition();
			plan.SetBounds(AABB::FromCenterExtents(center, Vec3(1.5f, 0.1f, 1.5f)));
			plan.AddItem(material, center, ShadowCasting::On);
			for (RHI::BufferHandle buffer : reads) {
				plan.Read(buffer, RHI::ResourceState::ShaderResource);
			}
		}

		void Record(ProceduralContext& context) override {
			shadowRecorded += context.GetPass() == ProceduralPass::Shadow ? 1u : 0u;
			const Vec3 center = GetOwner()->GetWorldPosition();
			const Vec3 corners[4] = {center + Vec3(-1.5f, 0.0f, -1.5f), center + Vec3(1.5f, 0.0f, -1.5f),
									 center + Vec3(1.5f, 0.0f, 1.5f), center + Vec3(-1.5f, 0.0f, 1.5f)};
			const u32 order[12] = {0, 2, 1, 0, 3, 2, 0, 1, 2, 0, 2, 3};
			MeshVertex vertices[12];
			for (u32 i = 0; i < 12; ++i) {
				vertices[i].position = corners[order[i]];
				vertices[i].normal = Vec3(0.0f, i < 6 ? 1.0f : -1.0f, 0.0f);
				vertices[i].tangent = Vec3(1.0f, 0.0f, 0.0f);
			}
			context.DrawTriangles(vertices, true);
		}
	};

	SLT_REGISTER_TYPE(BufferCaster)

	str NonBuffersPastSlots(const GraphicsInternal::RenderGraph& graph) {
		str found;
		for (u32 index = 0; index < graph.GetPassCount(); ++index) {
			const GraphicsInternal::GraphPass& pass = graph.GetPass(index);
			for (u32 slot = GraphicsInternal::MAX_PASS_ACCESSES; slot < pass.accessCount; ++slot) {
				const GraphicsInternal::GraphAccess& access = graph.GetAccess(pass.firstAccess + slot);
				if (graph.GetResource(access.resource).kind != GraphicsInternal::GraphResourceKind::Buffer) {
					found += str(pass.name) + " access " + std::to_string(slot) + "\n";
				}
			}
		}
		return found;
	}

	u32 TexturesWrittenBy(const GraphicsInternal::RenderGraph& graph, std::string_view name) {
		for (u32 index = 0; index < graph.GetPassCount(); ++index) {
			const GraphicsInternal::GraphPass& pass = graph.GetPass(index);
			if (name != pass.name) {
				continue;
			}
			u32 written = 0;
			for (u32 slot = 0; slot < pass.accessCount; ++slot) {
				const GraphicsInternal::GraphAccess& access = graph.GetAccess(pass.firstAccess + slot);
				written += access.write && graph.GetResource(access.resource).kind == GraphicsInternal::GraphResourceKind::Imported ? 1u : 0u;
			}
			return written;
		}
		return 0;
	}

	struct CasterStage {
		Handle<Scene> scene;
		Handle<Light> sun;
		Handle<BufferCaster> caster;
		Handle<Window> window;
		ViewTargetId target = INVALID_VIEW_TARGET;
		ViewDesc view;
		Vector<RHI::BufferHandle> buffers{GetMemoryResource(MemTag::Graphics)};

		void Build(Handle<MeshAsset> cube, Handle<MaterialAsset> material, u32 bufferCount) {
			scene = SceneSystem::CreateScene("CasterBuffers");
			Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
			ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
			ground->SetLocalScale(Vec3(40.0f, 0.4f, 40.0f));
			ground->AddComponent<MeshRenderer>()->SetMesh(cube);
			Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
			sunObject->SetLocalRotation(Quat::LookRotation(Vec3(0.6f, -0.8f, 0.0f).Normalized()));
			sun = sunObject->AddComponent<Light>();
			sun->SetIntensity(2.0f);
			Handle<SceneObject> casterObject = SceneSystem::CreateObject("Caster", scene);
			casterObject->SetLocalPosition(Vec3(0.0f, 2.0f, 0.0f));
			caster = casterObject->AddComponent<BufferCaster>();
			caster->material = material;
			const Vec3 eye(0.0f, 6.0f, -6.0f);
			if (TestPlatform::HasDisplay()) {
				WindowDesc windowDesc;
				windowDesc.title = "CasterBuffers";
				windowDesc.clientSize = {96, 96};
				windowDesc.flags = WindowFlags::Hidden;
				window = WindowSystem::Create(windowDesc);
				Handle<SceneObject> cameraObject = SceneSystem::CreateObject("Camera", scene);
				cameraObject->SetLocalPosition(eye);
				cameraObject->SetLocalRotation(Quat::LookRotation((Vec3::Zero() - eye).Normalized()));
				cameraObject->AddComponent<Camera>()->SetTargetWindow(window);
			}
			SceneSystem::EndFrame();
			RHI::Device& device = *RenderSystem::GetDevice();
			for (u32 i = 0; i < bufferCount; ++i) {
				RHI::BufferDesc desc;
				desc.size = 64;
				desc.usage = RHI::BufferUsage::Storage;
				desc.debugName = "CasterRead";
				buffers.push_back(device.CreateBufferResource(desc));
			}
			target = RenderSystem::CreateViewTarget({96, 96});
			view.view = Mat4::LookAt(eye, Vec3::Zero());
			view.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 200.0f);
			view.cameraPosition = eye;
			view.clearColor = Color::Black();
		}

		bool Render(Vector<u8>& pixels, Vec2I& size) {
			WindowSystem::PumpEvents();
			SceneSystem::EndFrame();
			RenderSystem::SubmitView(target, view);
			RenderSystem::RenderAll();
			return RenderSystem::ReadbackViewTarget(target, pixels, size);
		}

		void Release() {
			if (target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(target);
			}
			RHI::Device& device = *RenderSystem::GetDevice();
			device.WaitIdle();
			for (RHI::BufferHandle buffer : buffers) {
				device.DestroyResource(buffer);
			}
			buffers.clear();
			if (window.IsValid()) {
				WindowSystem::RequestDestroy(window);
				WindowSystem::PumpEvents();
			}
			SceneSystem::UnloadScene(scene);
		}
	};

	struct CasterBufferRun {
		bool read = false;
		bool moments = false;
		u32 frames = 0;
		u32 windowShadowFrames = 0;
		u32 shadowRecorded = 0;
		str pastSlots;
		ShadowDelta shadow{};
	};

	CasterBufferRun RenderCasterBuffers(Handle<MeshAsset> cube, Handle<MaterialAsset> material) {
		CasterBufferRun run;
		CasterStage stage;
		stage.Build(cube, material, 2 * GraphicsInternal::MAX_PASS_ACCESSES);
		Vector<u8> shadowed{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		run.read = true;
		for (u32 count = 0; count <= stage.buffers.size(); ++count) {
			stage.caster->reads.assign(stage.buffers.begin(), stage.buffers.begin() + count);
			run.read = stage.Render(shadowed, size) && run.read;
			if (const GraphicsInternal::RenderGraph* graph = GraphicsInternal::GetFrameGraph()) {
				++run.frames;
				run.pastSlots += NonBuffersPastSlots(*graph);
				run.moments = TexturesWrittenBy(*graph, "Render.View.Shadow") == 3;
				run.windowShadowFrames += TexturesWrittenBy(*graph, "Render.Window.Shadow") == 3 ? 1u : 0u;
			}
		}
		run.shadowRecorded = stage.caster->shadowRecorded;
		stage.sun->SetCastShadows(false);
		run.read = stage.Render(lit, size) && run.read;
		if (run.read) {
			run.shadow = CompareFrames(shadowed, lit, size);
		}
		stage.Release();
		return run;
	}

} // anonymous namespace

namespace {

	class MomentScissors : public RHI::CommandAudit {
	public:
		Vector<RectI> resolves{GetMemoryResource(MemTag::Graphics)};

		MomentScissors() { RHI::SetCommandAudit(this); }
		~MomentScissors() override { RHI::SetCommandAudit(nullptr); }

		MomentScissors(const MomentScissors&) = delete;
		MomentScissors& operator=(const MomentScissors&) = delete;

		void Breadcrumb(const char*) override {}
		void Resolve(RHI::TextureHandle, RHI::TextureHandle) override {}

		void BeginRenderPass(const RHI::RenderPassDesc& desc) override {
			_resolving = desc.colorAttachments.size() == 1 &&
						 RenderSystem::GetDevice()->GetTextureFormat(desc.colorAttachments[0].texture) == RHI::Format::RGBA32Float;
			if (_resolving) {
				resolves.push_back(RectI());
			}
		}

		void SetScissor(const RectI& rect) override {
			if (_resolving) {
				resolves.back() = rect;
			}
		}
	private:
		bool _resolving = false;
	};

	void UseSmallMoments(GraphicsProfile& profile) {
		profile.shadowDistance = 60.0f;
		profile.shadowCascades = 3;
		profile.shadowFirstCascadeDistance = 8.0f;
		profile.shadowAtlasSize = 1024;
		profile.shadowFilter = ShadowFilter::Moments;
	}

	constexpr const char* OFFSET_SHADOW_SOURCE =
		"#pragma shalltear_template lit\n"
		"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; float3 lookupOffset; };\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tShalltearLight sun = ShalltearLoadLight(0);\n"
		"\tfloat3 positionRWS = input.positionWS - sltCameraPosition;\n"
		"\tfloat shadow = ShalltearDirectionalShadow(sun.shadowIndex, sun.shadowCount, positionRWS + lookupOffset, ddx(positionRWS),\n"
		"\t\tddy(positionRWS), input.normalWS, sun.direction, ShalltearViewDepth(input.positionWS));\n"
		"\tsurface.baseColor = float3(0.0, 0.0, 0.0);\n"
		"\tsurface.emissive = shadow.xxx * 0.5 + baseColor.rgb * 0.0;\n"
		"}\n";

} // anonymous namespace

TEST_F(ShadowViewFixture, MomentsResolveOnlyViewedTexels) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseSmallMoments);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<Scene> scene = SceneSystem::CreateScene("MomentTexels");
	BuildOccludedScene(scene, Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)));
	SceneSystem::EndFrame();
	const ViewTargetId target = RenderSystem::CreateViewTarget({96, 96});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Vec3 eye(-6.0f, 5.0f, -15.0f);
	const Mat4 view = Mat4::LookAt(eye, Vec3(2.0f, 0.0f, 0.0f));
	const Mat4 projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
	ViewDesc desc;
	desc.view = view;
	desc.projection = projection;
	desc.cameraPosition = eye;
	desc.clearColor = Color::Black();
	desc.retainCascadeFit = true;
	auto resolvesOf = [&](const ViewDesc& submitted) {
		MomentScissors audit;
		RenderSystem::SubmitView(target, submitted);
		RenderSystem::RenderAll();
		return Vector<RectI>(audit.resolves);
	};
	const Vector<RectI> viewed = resolvesOf(desc);
	CascadeFit fits[MAX_SHADOW_CASCADES];
	const u32 count = RenderSystem::GetCascadeFit(target, {fits, std::size(fits)});
	if (count == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	ASSERT_EQ(count, 3u);
	ASSERT_EQ(viewed.size(), 3u);

	const Mat4 inverseView = view.Inverse();
	const f32 tanHalf = std::tan(27.5f * Math::DEG_TO_RAD);
	f32 share = 0.0f;
	for (u32 i = 0; i < count; ++i) {
		const RectI tile = GraphicsInternal::CascadeAtlasRect(i, 1024, count);
		const RectI& rect = viewed[i];
		EXPECT_TRUE(rect.Left() >= tile.Left() && rect.Top() >= tile.Top() && rect.Right() <= tile.Right() && rect.Bottom() <= tile.Bottom()) << i;
		share += static_cast<f32>(rect.size.x) * static_cast<f32>(rect.size.y) / (512.0f * 512.0f);
		const f32 nearest = i == 0 ? 0.1f : fits[i - 1].farDepth;
		for (u32 corner = 0; corner < 8; ++corner) {
			const f32 depth = (corner & 4u) ? fits[i].farDepth : nearest;
			const Vec4 point = inverseView * Vec4(((corner & 1u) ? tanHalf : -tanHalf) * depth, ((corner & 2u) ? tanHalf : -tanHalf) * depth, depth, 1.0f);
			const Vec4 clip = fits[i].viewProjection * point;
			const Vec2I texel(tile.Left() + static_cast<i32>((0.5f + 0.5f * clip.x) * 512.0f), tile.Top() + static_cast<i32>((0.5f - 0.5f * clip.y) * 512.0f));
			EXPECT_TRUE(rect.Contains(texel)) << i << ' ' << corner;
		}
	}
	EXPECT_LT(share / 3.0f, 0.8f);

	auto expectWholeTiles = [&](const ViewDesc& submitted) {
		const Vector<RectI> resolves = resolvesOf(submitted);
		ASSERT_EQ(resolves.size(), 3u);
		for (u32 i = 0; i < 3; ++i) {
			EXPECT_EQ(resolves[i], GraphicsInternal::CascadeAtlasRect(i, 1024, 3)) << i;
		}
	};
	ViewDesc fitted = desc;
	fitted.shadowFitView = &view;
	fitted.shadowFitProjection = &projection;
	ASSERT_NO_FATAL_FAILURE(expectWholeTiles(fitted));
	ViewDesc overlaid = desc;
	overlaid.debugOverlay = DebugOverlay::DirectionalAtlas;
	ASSERT_NO_FATAL_FAILURE(expectWholeTiles(overlaid));

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, ViewedMomentsMatchWholeTiles) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseSmallMoments);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("MomentTiles");
	Handle<Light> sun = BuildOccludedScene(scene, cube);
	for (u32 i = 0; i < 24; ++i) {
		Handle<SceneObject> post = SceneSystem::CreateObject("Post", scene);
		post->SetLocalPosition(Vec3(-14.0f + 5.5f * static_cast<f32>(i % 6), 0.4f, -12.0f + 8.0f * static_cast<f32>(i / 6)));
		post->SetLocalScale(Vec3(0.5f, 2.4f, 0.5f));
		post->AddComponent<MeshRenderer>()->SetMesh(cube);
	}
	SceneSystem::EndFrame();
	const ViewTargetId target = RenderSystem::CreateViewTarget({160, 160});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const Vec3 eyes[3] = {Vec3(-6.0f, 5.0f, -15.0f), Vec3(17.0f, 1.0f, 3.0f), Vec3(1.0f, 24.0f, 2.0f)};
	const Vec3 suns[2] = {Vec3(0.4f, -1.0f, 0.3f), Vec3(-0.9f, -0.5f, 0.2f)};
	Vector<u8> viewed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> whole{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	for (u32 blur = 0; blur <= 2; ++blur) {
		UseProfile([blur](GraphicsProfile& profile) { profile.shadowMomentBlur = static_cast<i32>(blur); });
		for (const Vec3& direction : suns) {
			sun->GetOwner()->SetLocalRotation(Quat::LookRotation(direction.Normalized()));
			SceneSystem::EndFrame();
			for (u32 at = 0; at < 3; ++at) {
				const Mat4 view = Mat4::LookAt(eyes[at], Vec3(0.5f, 0.0f, 0.0f));
				const Mat4 projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
				ViewDesc desc;
				desc.view = view;
				desc.projection = projection;
				desc.cameraPosition = eyes[at];
				desc.clearColor = Color::Black();
				ViewDesc fitted = desc;
				fitted.shadowFitView = &view;
				fitted.shadowFitProjection = &projection;
				auto render = [&](const ViewDesc& submitted, Vector<u8>& pixels) {
					RenderSystem::SubmitView(target, submitted);
					RenderSystem::RenderAll();
					ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
				};
				ASSERT_NO_FATAL_FAILURE(render(fitted, whole));
				if (RenderSystem::GetStats().shadowLights == 0) {
					RenderSystem::DestroyViewTarget(target);
					SceneSystem::UnloadScene(scene);
					GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
				}
				ASSERT_NO_FATAL_FAILURE(render(desc, viewed));
				sun->SetCastShadows(false);
				ASSERT_NO_FATAL_FAILURE(render(desc, lit));
				sun->SetCastShadows(true);
				EXPECT_EQ(viewed, whole) << "blur " << blur << " eye " << at << " sun " << direction.x;
				EXPECT_GT(CompareFrames(viewed, lit, size).darker, 200u) << "blur " << blur << " eye " << at << " sun " << direction.x;
			}
		}
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, OffsetLookupsReadResolvedMoments) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseSmallMoments);
	const Guid shaderGuid = AssetDatabase::CreateAsset(Path("project://Assets/Offset.hlsl"), StringHash("ShaderAsset"));
	const Guid materialGuid = AssetDatabase::CreateAsset(Path("project://Assets/Offset.mat"), StringHash("MaterialAsset"));
	ASSERT_TRUE(shaderGuid.IsValid());
	ASSERT_TRUE(materialGuid.IsValid());
	auto* shader = static_cast<ShaderAsset*>(AssetDatabase::LoadAssetByGuid(shaderGuid));
	auto* material = static_cast<MaterialAsset*>(AssetDatabase::LoadAssetByGuid(materialGuid));
	ASSERT_NE(shader, nullptr);
	ASSERT_NE(material, nullptr);
	if (shader->variants.empty()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable (run Scripts/fetch_prebuilt.py)";
	}
	FileSystem::WriteTextFile(Path("project://Assets/Offset.hlsl"), str(OFFSET_SHADOW_SOURCE));
	ASSERT_TRUE(shader->Import(FileSystem::Resolve(Path("project://Assets/Offset.hlsl"))));
	material->shaderGuid = shaderGuid;
	material->shader = Handle<ShaderAsset>(shader);
	material->SyncToLayout(shader->GetMaterialParamLayout(), {});

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("OffsetLookups");
	Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", scene);
	ground->SetLocalPosition(Vec3(0.0f, -0.2f, 0.0f));
	ground->SetLocalScale(Vec3(90.0f, 0.4f, 90.0f));
	Handle<MeshRenderer> groundRenderer = ground->AddComponent<MeshRenderer>();
	groundRenderer->SetMesh(cube);
	groundRenderer->SetMaterial(0, Handle<MaterialAsset>(material));
	Handle<SceneObject> roof = SceneSystem::CreateObject("Roof", scene);
	roof->SetLocalPosition(Vec3(0.0f, 12.0f, 0.0f));
	roof->SetLocalScale(Vec3(300.0f, 0.4f, 300.0f));
	Handle<MeshRenderer> roofRenderer = roof->AddComponent<MeshRenderer>();
	roofRenderer->SetMesh(cube);
	roofRenderer->SetCastShadows(ShadowCasting::ShadowsOnly);
	Handle<SceneObject> slats = SceneSystem::CreateObject("Slats", scene);
	slats->SetLocalRotation(Quat::FromEuler(Vec3(0.0f, 30.0f, 0.0f)));
	for (u32 i = 0; i < 60; ++i) {
		Handle<SceneObject> slat = SceneSystem::CreateObject("Slat", scene, slats);
		slat->SetLocalPosition(Vec3(-9.0f + 0.3f * static_cast<f32>(i), 0.8f, 0.0f));
		slat->SetLocalScale(Vec3(0.14f, 0.1f, 30.0f));
		Handle<MeshRenderer> renderer = slat->AddComponent<MeshRenderer>();
		renderer->SetMesh(cube);
		renderer->SetCastShadows(ShadowCasting::ShadowsOnly);
	}
	slats->SetActive(false);
	Handle<SceneObject> sunObject = SceneSystem::CreateObject("Sun", scene);
	sunObject->SetLocalRotation(Quat::LookRotation(Vec3(0.35f, -1.0f, 0.25f).Normalized()));
	sunObject->AddComponent<Light>();
	SceneSystem::EndFrame();

	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vec3 eye(0.0f, 9.0f, -6.0f);
	Mat4 view = Mat4::LookAt(eye, Vec3(0.0f, 0.0f, 0.5f));
	const Mat4 projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 500.0f);
	Vector<u8> viewed{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> whole{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	auto render = [&](const Vec3& offset, bool wholeTiles, Vector<u8>& pixels) {
		material->SetVec3("lookupOffset", offset);
		ViewDesc desc;
		desc.view = view;
		desc.projection = projection;
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		desc.retainCascadeFit = true;
		if (wholeTiles) {
			desc.shadowFitView = &view;
			desc.shadowFitProjection = &projection;
		}
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	};
	auto darkPixels = [&](const Vector<u8>& pixels) {
		u32 dark = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				dark += Luma(TexelAt(pixels, size, x, y)) < 100 ? 1u : 0u;
			}
		}
		return dark;
	};
	ASSERT_NO_FATAL_FAILURE(render(Vec3::Zero(), true, whole));
	CascadeFit fits[MAX_SHADOW_CASCADES];
	if (RenderSystem::GetCascadeFit(target, {fits, std::size(fits)}) != 3u) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	const u32 pixelCount = static_cast<u32>(size.x * size.y);
	ASSERT_EQ(darkPixels(whole), pixelCount);

	const Vec3 aside[4] = {Vec3(1.0f, 0.0f, 0.0f), Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, -1.0f)};
	roof->SetActive(false);
	SceneSystem::EndFrame();
	for (const Vec3& direction : aside) {
		for (f32 meters : {0.0f, 4.0f, 8.0f, 12.0f}) {
			ASSERT_NO_FATAL_FAILURE(render(direction * meters, false, viewed));
			EXPECT_EQ(darkPixels(viewed), 0u) << direction.x << ' ' << direction.z << " by " << meters;
		}
	}

	slats->SetActive(true);
	sunObject->SetLocalRotation(Quat::LookRotation(Vec3(0.02f, -1.0f, 0.01f).Normalized()));
	SceneSystem::EndFrame();
	eye = Vec3(0.0f, 7.9f, 0.0f);
	view = Mat4::LookAt(eye, Vec3(0.01f, 0.0f, 0.01f));
	for (const Vec3& direction : aside) {
		const Vec3 offset = direction * (17.0f * fits[0].worldTexelSize);
		ASSERT_NO_FATAL_FAILURE(render(offset, true, whole));
		ASSERT_NO_FATAL_FAILURE(render(offset, false, viewed));
		EXPECT_EQ(viewed, whole) << direction.x << ' ' << direction.z;
		EXPECT_GT(darkPixels(viewed), 300u);
	}

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
	AssetDatabase::UnloadAsset(meshAsset);
	AssetDatabase::UnloadAsset(material);
	AssetDatabase::UnloadAsset(shader);
}

TEST_F(ShadowViewFixture, SharedMomentsReachPastCamera) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile(UseSmallMoments);
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	const Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	ShadowCameraStage stage;
	ASSERT_TRUE(stage.Build(cube, "SharedMoments"));
	Handle<SceneObject> beam = SceneSystem::CreateObject("Beam", stage.scene);
	beam->SetLocalPosition(Vec3(7.0f, 1.2f, 0.0f));
	beam->SetLocalRotation(Quat::FromEuler(Vec3(0.0f, 40.0f, 0.0f)));
	beam->SetLocalScale(Vec3(24.0f, 0.3f, 0.6f));
	beam->AddComponent<MeshRenderer>()->SetMesh(cube);
	SceneSystem::EndFrame();

	const Vec3 eye(15.0f, 9.0f, 1.0f);
	ViewDesc desc = LookingAt(eye, Vec3(13.0f, 0.0f, -5.0f));
	desc.shadowCamera = stage.camera;
	Vector<u8> moments{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pcf{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	stage.Render(desc);
	if (RenderSystem::GetStats().shadowLights == 0) {
		stage.Release();
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 3u);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, moments, size));
	UseProfile([](GraphicsProfile& profile) { profile.shadowFilter = ShadowFilter::PCF; });
	stage.Render(desc);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, pcf, size));
	stage.sun->SetCastShadows(false);
	stage.Render(desc);
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(stage.viewTarget, lit, size));

	u32 dark = 0;
	u32 open = 0;
	u32 missed = 0;
	u32 stray = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const f32 full = static_cast<f32>(Luma(TexelAt(lit, size, x, y)));
			const f32 filtered = static_cast<f32>(Luma(TexelAt(pcf, size, x, y)));
			const f32 resolved = static_cast<f32>(Luma(TexelAt(moments, size, x, y)));
			if (full < 60.0f) {
				continue;
			}
			if (filtered < 0.4f * full) {
				++dark;
				missed += resolved > 0.6f * full ? 1u : 0u;
			} else if (filtered > 0.99f * full) {
				++open;
				stray += resolved < 0.8f * full ? 1u : 0u;
			}
		}
	}
	EXPECT_GT(dark, 500u);
	EXPECT_GT(open, 10000u);
	EXPECT_LT(missed * 50, dark);
	EXPECT_LT(stray * 50, dark);

	stage.Release();
}

TEST_F(ShadowViewFixture, MomentShadowsWithManyCasterBuffers) {
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	LogManager::SetGlobalLevel(LogLevel::Trace);
	auto sink = std::make_shared<WarningSink>();
	LogManager::AddSink(sink);
	for (int attempt = 0; attempt < 200 && !sink->Armed(); ++attempt) {
		SLT_LOG_INFO("Graphics", "{}", WarningSink::Sentinel);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	const bool armed = sink->Armed();

	InitializeWith();
	const bool available = RenderSystem::IsRenderingAvailable() && _mounted;
	CasterBufferRun run;
	if (available) {
		UseProfile([](GraphicsProfile& profile) {
			profile.shadowDistance = 20.0f;
			profile.shadowCascades = 2;
			profile.shadowAtlasSize = 512;
			profile.shadowFilter = ShadowFilter::Moments;
		});
		Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
		Asset* materialAsset = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
		if (meshAsset && materialAsset) {
			run = RenderCasterBuffers(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)),
									  Handle<MaterialAsset>(static_cast<MaterialAsset*>(materialAsset)));
		}
		for (Asset* asset : {meshAsset, materialAsset}) {
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
		}
	}

	LogManager::Terminate();
	const str captured = sink->Messages();
	sink.reset();
	JobSystem::Terminate();

	if (!available) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(armed);
	ASSERT_TRUE(run.read);
	ASSERT_EQ(run.frames, 2 * GraphicsInternal::MAX_PASS_ACCESSES + 1);
	if (!run.moments) {
		GTEST_SKIP() << "moments need a multisampled shadow depth";
	}
	EXPECT_EQ(run.pastSlots, "");
	EXPECT_EQ(captured, "");
	EXPECT_GE(run.shadowRecorded, run.frames);
	EXPECT_GT(run.shadow.darker, 300u);
	EXPECT_EQ(run.shadow.brighter, 0u);
	if (TestPlatform::HasDisplay()) {
		EXPECT_EQ(run.windowShadowFrames, run.frames);
	}
}

namespace {

	u32 PassesNamed(const GraphicsInternal::RenderGraph& graph, std::string_view name) {
		u32 found = 0;
		for (u32 index = 0; index < graph.GetPassCount(); ++index) {
			found += name == graph.GetPass(index).name ? 1u : 0u;
		}
		return found;
	}

	u32 BuffersReadBy(const GraphicsInternal::RenderGraph& graph, std::string_view name, const Vector<RHI::BufferHandle>& buffers) {
		u32 read = 0;
		for (u32 index = 0; index < graph.GetPassCount(); ++index) {
			const GraphicsInternal::GraphPass& pass = graph.GetPass(index);
			if (name != pass.name) {
				continue;
			}
			for (u32 slot = 0; slot < pass.accessCount; ++slot) {
				const RHI::BufferHandle buffer = graph.GetAccessBuffer(pass.firstAccess + slot);
				read += std::find(buffers.begin(), buffers.end(), buffer) != buffers.end() ? 1u : 0u;
			}
		}
		return read;
	}

} // anonymous namespace

TEST_F(ShadowViewFixture, DepthFitWindowSceneReadsCasterBuffers) {
	if (!TestPlatform::HasDisplay()) {
		GTEST_SKIP() << "no display in this process";
	}
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);
	UseProfile([](GraphicsProfile& profile) {
		profile.shadowDistance = 20.0f;
		profile.shadowCascadeFit = ShadowCascadeFit::VisibleDepth;
	});
	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	Asset* materialAsset = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
	ASSERT_NE(meshAsset, nullptr);
	ASSERT_NE(materialAsset, nullptr);
	CasterStage stage;
	stage.Build(Handle<MeshAsset>(static_cast<MeshAsset*>(meshAsset)), Handle<MaterialAsset>(static_cast<MaterialAsset*>(materialAsset)), 3);
	stage.caster->reads = stage.buffers;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	for (u32 frame = 0; frame < 2; ++frame) {
		EXPECT_TRUE(stage.Render(pixels, size));
	}
	const GraphicsInternal::RenderGraph* graph = GraphicsInternal::GetFrameGraph();
	ASSERT_NE(graph, nullptr);
	const u32 scenes = PassesNamed(*graph, "Render.Window.Scene");
	const u32 ranges = PassesNamed(*graph, "Render.Window.DepthRange");
	const u32 sceneReads = BuffersReadBy(*graph, "Render.Window.Scene", stage.buffers);
	const u32 rangeReads = BuffersReadBy(*graph, "Render.Window.DepthRange", stage.buffers);
	const u32 viewReads = BuffersReadBy(*graph, "Render.View.Scene", stage.buffers);
	stage.Release();
	AssetDatabase::UnloadAsset(materialAsset);
	AssetDatabase::UnloadAsset(meshAsset);

	if (ranges == 0) {
		GTEST_SKIP() << "depth range shader unavailable (dxcompiler.dll unavailable?)";
	}
	EXPECT_EQ(scenes, 1u);
	EXPECT_EQ(sceneReads, 3u);
	EXPECT_EQ(rangeReads, 0u);
	EXPECT_EQ(viewReads, 3u);
}

TEST_F(ShadowViewFixture, AtlasOverlayStaysInCorner) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("AtlasOverlay");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> plain{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> overlaid{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, plain, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	SubmitOverlay(target, DebugOverlay::DirectionalAtlas);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, overlaid, size));

	const QuadrantDelta delta = CompareQuadrants(plain, overlaid, size);
	EXPECT_GT(delta.Total(), 100u);
	EXPECT_EQ(delta.bottomRight, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, TheTwoAtlasOverlaysShowDifferentImages) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("AtlasOverlayModes");
	BuildOccludedScene(scene, cube);
	BuildPunctualRig(scene, cube, Vec3(0.0f, -1.0f, 0.0f), LightType::Spot);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> directional{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> punctual{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> plain{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderTo(target, plain, size);
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	SubmitOverlay(target, DebugOverlay::DirectionalAtlas);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, directional, size));
	SubmitOverlay(target, DebugOverlay::PunctualAtlas);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, punctual, size));

	EXPECT_GT(CompareQuadrants(plain, directional, size).Total(), 100u);
	EXPECT_GT(CompareQuadrants(plain, punctual, size).Total(), 100u);
	EXPECT_GT(CompareQuadrants(directional, punctual, size).Total(), 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

TEST_F(ShadowViewFixture, AtlasOverlaySurvivesDebugViewUnderIt) {
	InitializeWith();
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	ASSERT_TRUE(_mounted);

	Asset* meshAsset = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
	ASSERT_NE(meshAsset, nullptr);
	Handle<MeshAsset> cube(static_cast<MeshAsset*>(meshAsset));
	Handle<Scene> scene = SceneSystem::CreateScene("AtlasOverlayWithMode");
	BuildOccludedScene(scene, cube);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> tintOnly{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> tintAndAtlas{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	SubmitOverlay(target, DebugOverlay::None, DebugView::Cascades);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, tintOnly, size));
	if (RenderSystem::GetStats().shadowLights == 0) {
		RenderSystem::DestroyViewTarget(target);
		SceneSystem::UnloadScene(scene);
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}

	SubmitOverlay(target, DebugOverlay::DirectionalAtlas, DebugView::Cascades);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, tintAndAtlas, size));

	const QuadrantDelta delta = CompareQuadrants(tintOnly, tintAndAtlas, size);
	EXPECT_GT(delta.Total(), 100u);
	EXPECT_EQ(delta.bottomRight, 0u);

	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(scene);
}

namespace {

	u32 CountLit(const Vector<u8>& pixels, Vec2I size, u32* outRed = nullptr) {
		u32 lit = 0;
		u32 red = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const RGBA texel = TexelAt(pixels, size, x, y);
				if (texel.r > 24 || texel.g > 24 || texel.b > 24) {
					++lit;
					red += texel.r > texel.g + 40 ? 1u : 0u;
				}
			}
		}
		if (outRed) {
			*outRed = red;
		}
		return lit;
	}

	ViewDesc ViewFrom(f32 z) {
		ViewDesc desc = CubeView();
		desc.view = LookForwardView(Vec3(0.0f, 0.0f, z));
		desc.cameraPosition = Vec3(0.0f, 0.0f, z);
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 1000.0f);
		return desc;
	}

} // anonymous namespace

TEST_F(OffscreenViewFixture, LODGroupDrawsLevelForScreenHeight) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> detailed = AddCube(level, 1.6f);
	Handle<SceneObject> coarse = AddCube(level, -1.6f);
	if (!detailed.IsValid() || !coarse.IsValid()) {
		GTEST_SKIP();
	}
	Handle<LODGroup> group = SceneSystem::CreateObject("Group", level)->AddComponent<LODGroup>();
	group->AddLevel(0.3f).objects.push_back(detailed);
	group->AddLevel(0.15f).objects.push_back(coarse);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	auto halves = [&](f32 z, u32& left, u32& right) {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		ASSERT_TRUE(RenderAndRead(target, ViewFrom(z), pixels, size));
		CountHalves(pixels, size, left, right);
	};
	u32 left = 0;
	u32 right = 0;
	halves(-5.0f, left, right);
	EXPECT_EQ(left, 0u);
	EXPECT_GT(right, 20u);
	halves(-15.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);
	halves(-30.0f, left, right);
	EXPECT_EQ(left + right, 0u);

	group->EditLevel(0).objects.push_back(coarse);
	halves(-5.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_GT(right, 20u);
	halves(-15.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);
	group->EditLevel(0).objects.pop_back();

	Handle<SceneObject> late = SceneSystem::CreateObject("Late", level);
	late->SetLocalPosition(Vec3(1.6f, 0.0f, 0.0f));
	group->EditLevel(0).objects.push_back(late);
	SceneSystem::EndFrame();
	halves(-15.0f, left, right);
	Handle<MeshRenderer> lateRenderer = late->AddComponent<MeshRenderer>();
	lateRenderer->SetMesh(detailed->GetComponent<MeshRenderer>()->GetMesh());
	lateRenderer->SetMaterial(0, detailed->GetComponent<MeshRenderer>()->GetMaterial(0));
	SceneSystem::EndFrame();
	halves(-15.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);

	group->SetEnabled(false);
	halves(-30.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_GT(right, 0u);

	group->SetEnabled(true);
	SceneSystem::Destroy(detailed);
	SceneSystem::Destroy(late);
	SceneSystem::EndFrame();
	halves(-5.0f, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, LODCrossFadeSplitsPixelsBetweenLevels) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> plain = AddCube(level, 0.0f);
	Handle<SceneObject> red = AddCube(level, 0.0f);
	if (!plain.IsValid() || !red.IsValid()) {
		GTEST_SKIP();
	}
	MaterialAsset* tinted = red->GetComponent<MeshRenderer>()->GetMaterialInstance(0).Get();
	ASSERT_NE(tinted, nullptr);
	tinted->SetColor("baseColor", Color(1.0f, 0.0f, 0.0f, 1.0f));
	Handle<LODGroup> group = SceneSystem::CreateObject("Group", level)->AddComponent<LODGroup>();
	LODLevel& near = group->AddLevel(0.3f);
	near.objects.push_back(plain);
	near.fadeTransitionWidth = 1.0f;
	group->AddLevel(0.01f).objects.push_back(red);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	u32 reds = 0;
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-2.0f), pixels, size));
	const u32 solid = CountLit(pixels, size, &reds);
	ASSERT_GT(solid, 200u);
	EXPECT_EQ(reds, 0u);

	group->SetFadeMode(LODFadeMode::CrossFade);
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-2.0f), pixels, size));
	const u32 faded = CountLit(pixels, size, &reds);
	EXPECT_NEAR(static_cast<f32>(faded), static_cast<f32>(solid), static_cast<f32>(solid) * 0.03f);
	const f32 keep = (0.866f / 2.0f - 0.3f) / 0.7f;
	EXPECT_NEAR(static_cast<f32>(reds) / static_cast<f32>(faded), 1.0f - keep, 0.08f) << reds << " of " << faded;
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(OffscreenViewFixture, LODAnimatedCrossFadeFollowsViewClock) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> plain = AddCube(level, 0.0f);
	Handle<SceneObject> red = AddCube(level, 0.0f);
	if (!plain.IsValid() || !red.IsValid()) {
		GTEST_SKIP();
	}
	MaterialAsset* tinted = red->GetComponent<MeshRenderer>()->GetMaterialInstance(0).Get();
	ASSERT_NE(tinted, nullptr);
	tinted->SetColor("baseColor", Color(1.0f, 0.0f, 0.0f, 1.0f));
	Handle<LODGroup> group = SceneSystem::CreateObject("Group", level)->AddComponent<LODGroup>();
	group->AddLevel(0.3f).objects.push_back(plain);
	group->AddLevel(0.01f).objects.push_back(red);
	group->SetFadeMode(LODFadeMode::AnimatedCrossFade);
	group->SetCrossFadeDuration(0.5f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	f64 clock = 10.0;
	auto redShare = [&](f32 z) {
		ViewDesc desc = ViewFrom(z);
		desc.time = &clock;
		u32 reds = 0;
		EXPECT_TRUE(RenderAndRead(target, desc, pixels, size));
		const u32 lit = CountLit(pixels, size, &reds);
		EXPECT_GT(lit, 100u);
		return lit > 0 ? static_cast<f32>(reds) / static_cast<f32>(lit) : -1.0f;
	};
	EXPECT_EQ(redShare(-2.0f), 0.0f);
	EXPECT_EQ(redShare(-5.0f), 0.0f);
	clock = 10.25;
	EXPECT_NEAR(redShare(-5.0f), 0.5f, 0.08f);
	clock = 10.6;
	EXPECT_GT(redShare(-5.0f), 0.97f);
	clock = 10.725;
	EXPECT_GT(redShare(-2.0f), 0.97f);
	clock = 10.975;
	EXPECT_NEAR(redShare(-2.0f), 0.5f, 0.08f);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(MSAAViewFixture, VisibleDepthFitReadsMultisampledDepth) {
	InitializeAt(4);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAsset(Path("project://Assets/Msaa.slprofile")));
	ASSERT_NE(profile, nullptr);
	profile->shadowDistance = 120.0f;
	profile->shadowCascades = 4;
	profile->shadowFirstCascadeDistance = 8.0f;
	profile->shadowCascadeFit = ShadowCascadeFit::VisibleDepth;
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> wall = AddCube(level, 0.0f);
	if (!wall.IsValid()) {
		AssetDatabase::UnloadAsset(profile);
		GTEST_SKIP();
	}
	wall->SetLocalPosition(Vec3(0.0f, 10.0f, 15.0f));
	wall->SetLocalScale(Vec3(400.0f, 40.0f, 1.0f));
	Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", level);
	sun->SetLocalRotation(Quat::FromEuler(Vec3(52.0f, 37.0f, 11.0f)));
	sun->AddComponent<Light>()->SetIntensity(2.0f);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	CascadeFit fits[MAX_SHADOW_CASCADES];
	u32 count = 0;
	for (u32 frame = 0; frame < RHI::FRAMES_IN_FLIGHT + 3; ++frame) {
		ViewDesc desc = ViewFrom(0.0f);
		desc.view = Mat4::LookAt(Vec3(0.0f, 2.0f, 0.0f), Vec3(0.0f, 2.0f, 10.0f));
		desc.cameraPosition = Vec3(0.0f, 2.0f, 0.0f);
		desc.retainCascadeFit = true;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		count = RenderSystem::GetCascadeFit(target, {fits, MAX_SHADOW_CASCADES});
	}
	if (count > 0) {
		EXPECT_FLOAT_EQ(fits[count - 1].farDepth, 16.0f);
	} else {
		GTEST_SKIP() << "no shadowing light extracted (dxcompiler.dll unavailable?)";
	}
	AssetDatabase::UnloadAsset(profile);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}

TEST_F(MSAAViewFixture, LODBiasFromProfileKeepsDetailLonger) {
	InitializeAt(1);
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Handle<Scene> level = SceneSystem::CreateScene("Level");
	Handle<SceneObject> detailed = AddCube(level, 1.6f);
	Handle<SceneObject> coarse = AddCube(level, -1.6f);
	if (!detailed.IsValid() || !coarse.IsValid()) {
		GTEST_SKIP();
	}
	Handle<LODGroup> group = SceneSystem::CreateObject("Group", level)->AddComponent<LODGroup>();
	group->AddLevel(0.3f).objects.push_back(detailed);
	group->AddLevel(0.01f).objects.push_back(coarse);
	SceneSystem::EndFrame();

	ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	u32 left = 0;
	u32 right = 0;
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-15.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);

	auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAsset(Path("project://Assets/Msaa.slprofile")));
	ASSERT_NE(profile, nullptr);
	profile->lodBias = 2.0f;
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-15.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_EQ(left, 0u);
	EXPECT_GT(right, 0u);

	group->SetFadeMode(LODFadeMode::CrossFade);
	group->EditLevel(0).fadeTransitionWidth = 1.0f;
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-15.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_GT(right, 0u);
	profile->lodCrossFade = false;
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-15.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_EQ(left, 0u);
	EXPECT_GT(right, 0u);

	profile->lodBias = 1.0f;
	profile->maximumLODLevel = 1;
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-5.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);
	profile->maximumLODLevel = 5;
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderAndRead(target, ViewFrom(-5.0f), pixels, size));
	CountHalves(pixels, size, left, right);
	EXPECT_GT(left, 0u);
	EXPECT_EQ(right, 0u);
	AssetDatabase::UnloadAsset(profile);
	RenderSystem::DestroyViewTarget(target);
	SceneSystem::UnloadScene(level);
}
