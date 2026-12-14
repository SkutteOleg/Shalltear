#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include <map>
#include <utility>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	struct PatchArea {
		f64 x = 0.0;
		f64 z = 0.0;
		f64 size = 0.0;
		u32 level = 0;
	};

	PatchArea AreaOf(const TerrainImpl::PageStore& store, const TerrainImpl::SelectedPatch& patch) {
		const f64 pageSize = store.GetPageSize(patch.page.level);
		const u32 local = patch.node - TerrainImpl::NodeFirst(patch.depth);
		const f64 size = pageSize / static_cast<f64>(1u << patch.depth);
		PatchArea area;
		area.x = static_cast<f64>(patch.page.x) * pageSize + static_cast<f64>(local & ((1u << patch.depth) - 1)) * size;
		area.z = static_cast<f64>(patch.page.z) * pageSize + static_cast<f64>(local >> patch.depth) * size;
		area.size = size;
		area.level = patch.level;
		return area;
	}

	bool Overlap(const PatchArea& a, const PatchArea& b) {
		return a.x < b.x + b.size && b.x < a.x + a.size && a.z < b.z + b.size && b.z < a.z + a.size;
	}

} // anonymous namespace

class TerrainShadowTest : public TerrainRenderFixture {
protected:
	f32 Brightness(const Vector<u8>& pixels, Vec2I size, i32 x, i32 y) {
		const size_t index = (static_cast<size_t>(y) * size.x + x) * 4;
		return static_cast<f32>(pixels[index]) + static_cast<f32>(pixels[index + 1]) + static_cast<f32>(pixels[index + 2]);
	}

	bool RenderTo(ViewTargetId target, const ViewDesc& desc, Vector<u8>& pixels, Vec2I& size) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	}
};

TEST_F(TerrainShadowTest, RidgeShadowsASlope) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(25.0f, 90.0f, 0.0f), true, 4.0f);
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 eye(0.0f, 50.0f, 0.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 128.0f);
	desc.tonemap = false;

	Vector<u8> casting{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderTo(target, desc, casting, size));
	TerrainImpl::TerrainAccess::SetCastShadows(*terrain, ShadowCasting::Off);
	Vector<u8> open{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderTo(target, desc, open, size));

	const f32 leftOpen = Brightness(open, size, 8, 32);
	const f32 rightOpen = Brightness(open, size, 50, 32);
	ASSERT_GT(leftOpen, 0.0f);
	ASSERT_GT(rightOpen, 0.0f);
	const f32 left = Brightness(casting, size, 8, 32) / leftOpen;
	const f32 right = Brightness(casting, size, 50, 32) / rightOpen;
	EXPECT_LT(std::min(left, right), 0.8f);
	EXPECT_GT(std::max(left, right), 0.95f);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainShadowTest, ShadowMapHasTheViewsSurface) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(40.0f, 60.0f, 0.0f), true);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, static_cast<f32>(ModelHeight(300.0, 200.0) + 3.0), 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = Looking(eye, eye + Vec3(0.0f, -0.3f, 1.0f), 60.0f);
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();

	TerrainImpl::TerrainRuntime* runtime = Runtime();
	ASSERT_NE(runtime, nullptr);
	const TerrainImpl::PageStore& store = runtime->GetStore();
	i32 viewIndex = -1;
	for (u32 at = 0; at < runtime->GetSelectionCount(); ++at) {
		if (runtime->GetSelectionView(at).planeCount == 5) {
			viewIndex = static_cast<i32>(at);
		}
	}
	ASSERT_GE(viewIndex, 0);
	Vector<PatchArea> seen{GetMemoryResource(MemTag::Scene)};
	for (const TerrainImpl::SelectedPatch& patch : runtime->GetSelection(static_cast<u32>(viewIndex))) {
		seen.push_back(AreaOf(store, patch));
	}
	u32 shadows = 0;
	u32 shared = 0;
	u32 differing = 0;
	for (u32 at = 0; at < runtime->GetSelectionCount(); ++at) {
		if (static_cast<i32>(at) == viewIndex) {
			continue;
		}
		++shadows;
		for (const TerrainImpl::SelectedPatch& patch : runtime->GetSelection(at)) {
			const PatchArea area = AreaOf(store, patch);
			for (const PatchArea& other : seen) {
				if (!Overlap(area, other)) {
					continue;
				}
				const bool same = area.x == other.x && area.z == other.z && area.size == other.size && area.level == other.level;
				shared += same ? 1u : 0u;
				differing += same ? 0u : 1u;
			}
		}
	}
	EXPECT_GT(shadows, 0u);
	EXPECT_GT(shared, 4u);
	EXPECT_EQ(differing, 0u);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainShadowTest, HillBehindTheCameraCasts) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(20.0f, 90.0f, 0.0f), true, 4.0f);
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 eye(45.0f, 12.0f, 0.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = Looking(eye, Vec3(75.0f, 0.0f, 0.0f), 50.0f);
	desc.tonemap = false;

	Vector<u8> casting{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderTo(target, desc, casting, size));
	TerrainImpl::TerrainAccess::SetCastShadows(*terrain, ShadowCasting::Off);
	Vector<u8> open{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderTo(target, desc, open, size));

	const f32 shaded = Brightness(casting, size, 32, 40);
	const f32 lit = Brightness(open, size, 32, 40);
	EXPECT_GT(lit, 0.0f);
	EXPECT_LT(shaded, lit * 0.8f);
	RenderSystem::DestroyViewTarget(target);
}

#endif
