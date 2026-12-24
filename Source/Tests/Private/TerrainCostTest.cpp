#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainModelView.h"
#include "TerrainRenderFixture.h"
#include "ThreadAllocationWatch.h"

#include "Draw/PatchRecords.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

using namespace Shalltear;
using namespace TerrainTest;

#if defined(SHALLTEAR_CONFIG_RELEASE)

namespace {

	constexpr f64 SELECTION_BUDGET_US = 100.0;
	constexpr f64 RECORD_BUDGET_US = 10.0;

	template <typename Work>
	f64 MedianMicroseconds(u32 runs, Work&& work) {
		std::vector<f64> times;
		times.reserve(runs);
		for (u32 run = 0; run < runs; ++run) {
			const auto start = std::chrono::steady_clock::now();
			work();
			times.push_back(std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - start).count());
		}
		std::sort(times.begin(), times.end());
		return times[times.size() / 2];
	}

	TerrainImpl::StoreSettings ModelSettings() {
		TerrainImpl::StoreSettings settings;
		settings.fullDistance = 256.0f;
		settings.budget = 256;
		return settings;
	}

	ProceduralLODView ModelLODView() {
		ProceduralLODView lod;
		lod.origin = ModelEye();
		lod.scale = ModelScale();
		lod.perspective = true;
		return lod;
	}

} // anonymous namespace

#endif

class TerrainCostTest : public TerrainRenderFixture {};

TEST_F(TerrainCostTest, SteadyFrameAllocatesNothing) {
	constexpr u32 FRAMES = 60;
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(120, 140, 90, 255));
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), true);
	MakeTerrain(scene, Shape::Model, 8);
	const Vec3 eye = ModelEye();
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({256, 144});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = Looking(eye, eye + Vec3(0.0f, -0.2f, 1.0f), 60.0f);
	ASSERT_TRUE(SettleLayers(target, desc));
	const auto frames = [&](u32 count) {
		for (u32 frame = 0; frame < count; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			RenderSystem::GetDevice()->WaitIdle();
			if (_terrain->GetOwner()->IsActiveSelf()) {
				TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
			}
		}
	};
	frames(30);
	ThreadAllocationWatch::Watch(std::this_thread::get_id());
	frames(FRAMES);
	ThreadAllocationWatch::Stop();
	const u64 withTerrain = ThreadAllocationWatch::GetCount();

	_terrain->GetOwner()->SetActive(false);
	SceneSystem::EndFrame();
	frames(30);
	ThreadAllocationWatch::Watch(std::this_thread::get_id());
	frames(FRAMES);
	ThreadAllocationWatch::Stop();
	const u64 without = ThreadAllocationWatch::GetCount();
	RenderSystem::DestroyViewTarget(target);
	EXPECT_LT(withTerrain, without + FRAMES / 2);
}

TEST_F(TerrainCostTest, SelectionIsWithinFourBudgets) {
#if !defined(SHALLTEAR_CONFIG_RELEASE)
	GTEST_SKIP() << "timed in Release builds";
#else
	FunctionSource source(ModelGrid(), 8, Shape::Model, NodeForm::Model);
	TerrainImpl::PageStore store(source, ModelSettings());
	ASSERT_TRUE(store.Initialize());
	const TerrainImpl::StoreViewer viewer{ModelEye(), 1.0f};
	store.Finish({&viewer, 1});
	const TerrainImpl::SelectionView view = ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f));
	TerrainImpl::PatchSelector selector;
	u32 patches = 0;
	const f64 median = MedianMicroseconds(400, [&]() { patches = selector.Select(store, view); });
	EXPECT_GT(patches, 50u);
	EXPECT_LT(median, 4.0 * SELECTION_BUDGET_US) << patches << " patches";
#endif
}

TEST_F(TerrainCostTest, RecordIsWithinFourBudgets) {
#if !defined(SHALLTEAR_CONFIG_RELEASE)
	GTEST_SKIP() << "timed in Release builds";
#else
	FunctionSource source(ModelGrid(), 8, Shape::Model, NodeForm::Model);
	TerrainImpl::PageStore store(source, ModelSettings());
	ASSERT_TRUE(store.Initialize());
	const TerrainImpl::StoreViewer viewer{ModelEye(), 1.0f};
	store.Finish({&viewer, 1});
	TerrainImpl::PatchSelector selector;
	ASSERT_GT(selector.Select(store, ModelView(ModelEye(), Vec3(0.0f, 0.0f, 1.0f))), 50u);
	const std::span<const TerrainImpl::SelectedPatch> patches = selector.GetPatches();
	std::vector<TerrainImpl::GPUTerrainPatch> records(patches.size());
	const ProceduralLODView lod = ModelLODView();
	const f64 median = MedianMicroseconds(400, [&]() { TerrainImpl::WritePatchRecords(patches, store.GetGrid(), Vec3{}, lod, 2.0f, records.data()); });
	EXPECT_LT(median, 4.0 * RECORD_BUDGET_US) << patches.size() << " patches";
	EXPECT_EQ(records.back().page, patches.back().slot);
#endif
}

#endif
