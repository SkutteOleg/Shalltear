#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Sources/EditorSource.h"
#include "Store/PageStore.h"
#include "TerrainRuntime.h"

#include "Shalltear/Core/Jobs/JobSystem.h"

#include <filesystem>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	TerrainImpl::StoreSettings SmallSettings() {
		TerrainImpl::StoreSettings settings;
		settings.fullDistance = 128.0f;
		settings.budget = 64;
		return settings;
	}

} // anonymous namespace

TEST(TerrainEditorSourceTest, ReadsNoTileOnTheMainThread) {
	const bool ownJobs = JobSystem::GetWorkerCount() == 0;
	if (ownJobs) {
		JobSystem::Initialize();
	}
	const std::filesystem::path folder = MakeTerrainScratch("editor_source_threads");
	const TerrainImpl::TerrainGrid grid = ModelGrid(2);
	const Vector<TerrainTools::TileFile> files = WriteTileFiles(folder, grid, 0, 0, 4, 4);
	ASSERT_EQ(files.size(), 16u);
	auto* source = New<TerrainTools::EditorSource>(MemTag::Scene, grid, files, Path((folder / "terrain.slterrainfar").generic_string()));
	{
		TerrainImpl::TerrainRuntime runtime(source, SmallSettings());
		for (u32 round = 0; round < 5000 && !runtime.Initialize(); ++round) {
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		ASSERT_TRUE(runtime.IsInitialized());
		const TerrainImpl::StoreViewer viewer{Vec3(700.0f, 50.0f, 900.0f), 1.0f};
		runtime.GetStore().Finish({&viewer, 1});
		EXPECT_GT(runtime.GetStore().GetCounters().resident, 8u);
		EXPECT_GT(source->GetReader().GetLoads(), 0u);
		EXPECT_EQ(source->GetReader().GetLoadsOnOwnerThread(), 0u);
		EXPECT_TRUE(source->GetFarCache()->IsBuilt());
	}
	std::filesystem::remove_all(folder);
	if (ownJobs) {
		JobSystem::Terminate();
	}
}

class TerrainEditorSourceDrawTest : public TerrainRenderFixture {
protected:
	void TearDown() override {
		TerrainImpl::UnregisterSourceFactoriesOwnedBy(&_files);
		TerrainRenderFixture::TearDown();
		if (!_folder.empty()) {
			std::filesystem::remove_all(_folder);
		}
	}

	static TerrainImpl::IPageSource* MakeFileSource(const TerrainAsset&, void* user) {
		auto* self = static_cast<TerrainEditorSourceDrawTest*>(user);
		return New<TerrainTools::EditorSource>(MemTag::Scene, self->_grid, self->_files, Path((self->_folder / "terrain.slterrainfar").generic_string()));
	}

	std::filesystem::path _folder;
	TerrainImpl::TerrainGrid _grid = ModelGrid(2);
	Vector<TerrainTools::TileFile> _files{GetMemoryResource(MemTag::Scene)};
};

TEST_F(TerrainEditorSourceDrawTest, DrawsFromTileFiles) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_folder = MakeTerrainScratch("editor_source_draw");
	_files = WriteTileFiles(_folder, _grid, -4, -4, 8, 8);
	ASSERT_EQ(_files.size(), 64u);
	TerrainImpl::RegisterSourceFactory(&MakeFileSource, this, &_files);

	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 2);
	const Vec3 eye(300.0f, 200.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 32.0f);
	desc.projection = Mat4::OrthographicReverseZ(-16.0f, 16.0f, -16.0f, 16.0f, 100.0f, 200.0f);
	desc.debugView = DebugView::Depth;
	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	const Vec3 high(0.0f, 3000.0f, 0.0f);
	ASSERT_TRUE(Settle(high));
	const TerrainImpl::PageStore& store = Runtime()->GetStore();
	EXPECT_EQ(store.GetTopLevel(), 3u);
	EXPECT_NE(store.FindResident(TerrainImpl::PageKey{-1, -1, 3}), nullptr);
	ViewDesc wide = LookingDown(high, 2000.0f);
	wide.projection = Mat4::OrthographicReverseZ(-1000.0f, 1000.0f, -1000.0f, 1000.0f, 100.0f, 4000.0f);
	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	for (u32 frame = 0; frame < 2; ++frame) {
		RenderSystem::SubmitView(target, wide);
		RenderSystem::RenderAll();
	}
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, lit, size));
	u32 dark = 0;
	for (size_t at = 0; at < lit.size(); at += 4) {
		dark += lit[at] < 10 ? 1u : 0u;
	}
	EXPECT_EQ(dark, 0u);

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID), "\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(_grid, Shape::Model, 270, 170, 60);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));
	for (u32 row = 0; row < 3; ++row) {
		for (u32 column = 0; column < 3; ++column) {
			const size_t index = (static_cast<size_t>(12 + row * 20) * size.x + 12 + column * 20) * 4;
			EXPECT_NEAR(static_cast<i32>(drawn[index]), static_cast<i32>(expected[index]), 3) << "pixel " << 12 + column * 20 << ", " << 12 + row * 20;
		}
	}
	RenderSystem::DestroyViewTarget(target);
}

#endif
