#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

using namespace Shalltear;
using namespace TerrainTest;

class TerrainCrackTest : public TerrainRenderFixture {};

TEST_F(TerrainCrackTest, NoPlaneShowsThroughOnAPath) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	MaterialAsset* magenta = LoadUnlitColor("Magenta.mat", Color(1.0f, 0.0f, 1.0f, 1.0f));
	ASSERT_NE(magenta, nullptr);
	Handle<Reference> floor = SceneSystem::CreateObject("Floor", scene)->AddComponent<Reference>();
	floor->material = Handle<MaterialAsset>(magenta);
	floor->triangles = Floor(ModelGrid().heightBase - 10.0f, 1000.0f);
	SceneSystem::EndFrame();
	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	u32 frames = 0;
	u32 seen = 0;
	for (u32 step = 0; step < 64; ++step) {
		const f64 x = 400.0 + 5.0 * step;
		const Vec3 eye(static_cast<f32>(x), static_cast<f32>(ModelHeight(x, 200.0) + 20.0), 200.0f);
		ASSERT_TRUE(Settle(eye));
		ViewDesc desc = Looking(eye, eye + Vec3(0.0f, -0.7f, 1.0f), 60.0f);
		desc.tonemap = false;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
		u32 through = 0;
		u32 terrain = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			through += pixels[at] > 200 && pixels[at + 1] < 80 && pixels[at + 2] > 200 ? 1u : 0u;
			terrain += pixels[at + 1] > 20 ? 1u : 0u;
		}
		frames += through > 0 ? 1u : 0u;
		seen += through;
		EXPECT_GT(terrain, static_cast<u32>(size.x * size.y / 2)) << "step " << step;
	}
	EXPECT_EQ(seen, 0u) << frames << " of 64 frames show the plane";
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainCrackTest, NoWallUnderTheEdge) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	MaterialAsset* magenta = LoadUnlitColor("Magenta.mat", Color(1.0f, 0.0f, 1.0f, 1.0f));
	ASSERT_NE(magenta, nullptr);
	Handle<Reference> floor = SceneSystem::CreateObject("Floor", scene)->AddComponent<Reference>();
	floor->material = Handle<MaterialAsset>(magenta);
	floor->triangles = Floor(-40.0f, 4096.0f);
	SceneSystem::EndFrame();
	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const f32 edge = static_cast<f32>(TerrainImpl::PAGE_CELLS * ModelGrid().tilePages) * ModelGrid().spacing;
	const Vec3 eye(12.0f, 5.0f, edge + 30.0f);
	ASSERT_TRUE(Settle(eye));
	ViewDesc desc = Looking(eye, Vec3(12.0f, 0.0f, edge), 60.0f);
	desc.tonemap = false;
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	u32 ground = 0;
	u32 wall = 0;
	for (i32 row = 0; row < size.y; ++row) {
		for (i32 column = 0; column < size.x; ++column) {
			const u8* pixel = pixels.data() + (static_cast<size_t>(row) * static_cast<size_t>(size.x) + static_cast<size_t>(column)) * 4;
			if (row >= size.y / 2 - 14 && row < size.y / 2 - 4) {
				ground += pixel[1] > 20 ? 1u : 0u;
			} else if (row > size.y / 2 + 8) {
				wall += pixel[0] > 200 && pixel[1] < 80 && pixel[2] > 200 ? 0u : 1u;
			}
		}
	}
	EXPECT_GT(ground, static_cast<u32>(size.x * 9));
	EXPECT_EQ(wall, 0u);
	RenderSystem::DestroyViewTarget(target);
}

#endif
