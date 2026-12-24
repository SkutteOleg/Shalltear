#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include <cmath>

using namespace Shalltear;
using namespace TerrainTest;

class TerrainViewsTest : public TerrainRenderFixture {
protected:
	static TerrainImpl::PageKey PageUnder(const Vec3& point) {
		return TerrainImpl::PageKey{static_cast<i32>(std::floor(point.x / 256.0f)), static_cast<i32>(std::floor(point.z / 256.0f)), 0};
	}

	static f32 Across(const TerrainImpl::SelectedPatch& patch, const Vec3& eye) {
		const u32 local = patch.node - TerrainImpl::NodeFirst(patch.depth);
		const f32 page = 256.0f * static_cast<f32>(1u << patch.page.level);
		const f32 node = page / static_cast<f32>(1u << patch.depth);
		const f32 x = static_cast<f32>(patch.page.x) * page + (static_cast<f32>(local & ((1u << patch.depth) - 1)) + 0.5f) * node;
		const f32 z = static_cast<f32>(patch.page.z) * page + (static_cast<f32>(local >> patch.depth) + 0.5f) * node;
		return std::sqrt((x - eye.x) * (x - eye.x) + (z - eye.z) * (z - eye.z));
	}

	static u8 Finest(std::span<const TerrainImpl::SelectedPatch> patches) {
		u8 finest = 255;
		for (const TerrainImpl::SelectedPatch& patch : patches) {
			finest = std::min(finest, patch.level);
		}
		return finest;
	}

	static bool WantedAreResident(const TerrainImpl::PageStore& store) {
		Vector<TerrainImpl::PageKey> keys{GetMemoryResource(MemTag::Scene)};
		store.GetWantedKeys(keys);
		for (const TerrainImpl::PageKey& key : keys) {
			if (!store.FindResident(key)) {
				return false;
			}
		}
		return store.GetCounters().reading == 0;
	}

	static u32 TerrainPixels(const Vector<u8>& pixels) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += pixels[at] + pixels[at + 1] + pixels[at + 2] > 24 ? 1u : 0u;
		}
		return count;
	}
};

TEST_F(TerrainViewsTest, TwoViewsShareOneSetOfPages) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 8);
	const Vec3 first(700.0f, static_cast<f32>(ModelHeight(700.0, 300.0) + 6.0), 300.0f);
	const Vec3 second(4700.0f, static_cast<f32>(ModelHeight(4700.0, 2300.0) + 6.0), 2300.0f);
	ASSERT_TRUE(Settle(first));
	TerrainImpl::TerrainRuntime* runtime = Runtime();
	ASSERT_NE(runtime, nullptr);
	const u32 alone = runtime->GetStore().GetCounters().resident;

	const ViewTargetId targets[2] = {RenderSystem::CreateViewTarget({128, 128}), RenderSystem::CreateViewTarget({128, 128})};
	ASSERT_NE(targets[0], INVALID_VIEW_TARGET);
	ASSERT_NE(targets[1], INVALID_VIEW_TARGET);
	const ViewDesc views[2] = {Looking(first, first + Vec3(0.0f, -0.25f, 1.0f), 60.0f), Looking(second, second + Vec3(0.0f, -0.25f, -1.0f), 60.0f)};
	const TerrainImpl::PageKey under[2] = {PageUnder(first), PageUnder(second)};
	bool settled = false;
	for (u32 frame = 0; frame < 2000 && !settled; ++frame) {
		RenderSystem::SubmitView(targets[0], views[0]);
		RenderSystem::SubmitView(targets[1], views[1]);
		RenderSystem::RenderAll();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
		const TerrainImpl::PageStore& store = runtime->GetStore();
		settled = store.FindResident(under[0]) && store.FindResident(under[1]) && WantedAreResident(store);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	ASSERT_TRUE(settled);
	RenderSystem::SubmitView(targets[0], views[0]);
	RenderSystem::SubmitView(targets[1], views[1]);
	RenderSystem::RenderAll();

	const TerrainImpl::StoreCounters counters = runtime->GetStore().GetCounters();
	EXPECT_GT(counters.resident, alone);
	EXPECT_LE(counters.resident, runtime->GetStore().GetSlotCapacity());
	ASSERT_EQ(runtime->GetSelectionCount(), 2u);
	for (u32 view = 0; view < 2; ++view) {
		const Vec3 eye = view == 0 ? first : second;
		u32 found = 2;
		for (u32 index = 0; index < 2; ++index) {
			found = (runtime->GetSelectionView(index).viewpoint - eye).Length() < 0.01f ? index : found;
		}
		ASSERT_LT(found, 2u) << "view " << view;
		const std::span<const TerrainImpl::SelectedPatch> patches = runtime->GetSelection(found);
		const Vec3 other = view == 0 ? second : first;
		const u8 finest = Finest(patches);
		ASSERT_LT(finest, 8u) << "view " << view;
		for (const TerrainImpl::SelectedPatch& patch : patches) {
			EXPECT_GT(Across(patch, other), 500.0f) << "view " << view;
			if (patch.level == finest) {
				EXPECT_LT(Across(patch, eye), 300.0f) << "view " << view;
			}
		}

		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(targets[view], pixels, size));
		EXPECT_GT(TerrainPixels(pixels), static_cast<u32>(size.x * size.y / 4)) << "view " << view;
	}
	RenderSystem::DestroyViewTarget(targets[0]);
	RenderSystem::DestroyViewTarget(targets[1]);
}

TEST_F(TerrainViewsTest, LookingAwayKeepsThePages) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 800.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc ground = Looking(eye, eye + Vec3(0.0f, -0.5f, 1.0f), 60.0f);
	for (u32 frame = 0; frame < 4; ++frame) {
		RenderSystem::SubmitView(target, ground);
		RenderSystem::RenderAll();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
	}
	TerrainImpl::TerrainRuntime* runtime = Runtime();
	ASSERT_NE(runtime, nullptr);
	const u32 resident = runtime->GetStore().GetCounters().resident;
	const u64 dropped = runtime->GetStore().GetCounters().dropped;

	const ViewDesc sky = Looking(eye, eye + Vec3(0.0f, 1.0f, 0.5f), 60.0f);
	for (u32 frame = 0; frame < 8; ++frame) {
		RenderSystem::SubmitView(target, sky);
		RenderSystem::RenderAll();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
	}
	EXPECT_TRUE(_terrain->IsCulled());
	EXPECT_EQ(runtime->GetStore().GetCounters().dropped, dropped);
	EXPECT_EQ(runtime->GetStore().GetCounters().resident, resident);
	RenderSystem::DestroyViewTarget(target);
}

#endif
