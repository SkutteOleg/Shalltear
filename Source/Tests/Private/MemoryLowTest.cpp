#include "TestsPCH.h"

#include "Graphics/RenderGraph.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Window.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

using namespace Shalltear;

namespace {

	class MemoryLowTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		bool _engineMounted = false;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			_root = std::filesystem::temp_directory_path() / ("shalltear_memorylow_" + std::to_string(counter.fetch_add(1)));
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
			std::filesystem::create_directories(_root, ec);
			std::ofstream(_root / "Note.txt") << "parked until memory runs low";
			FileSystem::Mount("project", Path(_root.generic_string()));
			std::filesystem::path probe = std::filesystem::current_path(ec);
			for (int depth = 0; depth < 6 && !probe.empty() && !_engineMounted; ++depth) {
				if (std::filesystem::exists(probe / "EngineAssets", ec)) {
					FileSystem::Mount("engine", Path((probe / "EngineAssets").generic_string()));
					_engineMounted = true;
				}
				probe = probe.parent_path();
			}
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			AssetDatabase::Terminate();
			if (_engineMounted) {
				FileSystem::Unmount("engine");
			}
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}
	};

} // anonymous namespace

TEST_F(MemoryLowTest, UnreferencedAssetsAreFreed) {
	Asset* note = AssetDatabase::LoadAsset(Path("project://Note.txt"));
	ASSERT_NE(note, nullptr);
	const Guid id = note->assetId;
	AssetDatabase::UnloadAsset(note);
	ASSERT_NE(AssetDatabase::FindLoadedByGuid(id), nullptr);

	ApplicationEvents::MemoryLow.Publish(EventBus::GetGlobal(), ApplicationMemoryLowEvent{});
	EXPECT_EQ(AssetDatabase::FindLoadedByGuid(id), nullptr);
}

TEST_F(MemoryLowTest, ReferencedAssetsStay) {
	Asset* note = AssetDatabase::LoadAsset(Path("project://Note.txt"));
	ASSERT_NE(note, nullptr);
	ApplicationEvents::MemoryLow.Publish(EventBus::GetGlobal(), ApplicationMemoryLowEvent{});
	EXPECT_EQ(AssetDatabase::FindLoadedByGuid(note->assetId), note);
	AssetDatabase::UnloadAsset(note);
}

TEST_F(MemoryLowTest, RendererFreesPooledFrameTargets) {
	WindowSystem::Initialize();
	RenderSystem::Initialize();
	if (!RenderSystem::IsRenderingAvailable()) {
		RenderSystem::Terminate();
		WindowSystem::Terminate();
		GTEST_SKIP() << "no Vulkan device available";
	}
	const ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc;
	desc.view = Mat4::LookAt(Vec3(0.0f, 1.0f, -4.0f), Vec3::Zero());
	desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 100.0f);
	desc.cameraPosition = Vec3(0.0f, 1.0f, -4.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_NE(GraphicsInternal::GetFrameGraph(), nullptr);
	EXPECT_GT(GraphicsInternal::GetFrameGraph()->GetPoolSize(), 0u);
	const u32 textures = RenderSystem::GetDevice()->GetLiveTextureCount();

	ApplicationEvents::MemoryLow.Publish(EventBus::GetGlobal(), ApplicationMemoryLowEvent{});
	EXPECT_EQ(GraphicsInternal::GetFrameGraph()->GetPoolSize(), 0u);
	EXPECT_LT(RenderSystem::GetDevice()->GetLiveTextureCount(), textures);

	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	EXPECT_GT(GraphicsInternal::GetFrameGraph()->GetPoolSize(), 0u);
	RenderSystem::DestroyViewTarget(target);
	RenderSystem::Terminate();
	WindowSystem::Terminate();
}
