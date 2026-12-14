#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"
#include "TestPlatform.h"

using namespace Shalltear;
using namespace TerrainTest;

class TerrainHoleTest : public TerrainRenderFixture {
protected:
	static bool Draw(ViewTargetId target, const ViewDesc& desc, Vector<u8>& pixels, Vec2I& size) {
		for (u32 frame = 0; frame < 2; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
		}
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	}
};

TEST_F(TerrainHoleTest, HoleFreeTerrainSkipsTheTest) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler for the hole-free variant";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), true);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(100.0f, static_cast<f32>(ModelHeight(100.0, 100.0) + 30.0), 100.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 32.0f);
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> solid{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(target, desc, solid, size));
	EXPECT_TRUE(Runtime()->GetPools()->DrawsWithoutHoles());

	_weights = [](f64 x, f64 z, std::span<f64> weights) {
		weights[0] = 1.0;
		return x > 700.0 && x < 760.0 && z > 700.0 && z < 760.0 ? 0.0 : 1.0;
	};
	_terrain->GetOwner()->SetActive(false);
	SceneSystem::EndFrame();
	_terrain->GetOwner()->SetActive(true);
	SceneSystem::EndFrame();
	ASSERT_TRUE(Settle(eye));
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> tested{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(target, desc, tested, size));
	EXPECT_FALSE(Runtime()->GetPools()->DrawsWithoutHoles());
	i32 largest = 0;
	for (size_t at = 0; at < solid.size(); ++at) {
		largest = std::max(largest, std::abs(static_cast<i32>(solid[at]) - static_cast<i32>(tested[at])));
	}
	EXPECT_LE(largest, 2);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainHoleTest, SceneShadowAndValueSeeTheHole) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_weights = [](f64 x, f64 z, std::span<f64> weights) {
		weights[0] = 1.0;
		return x > 95.5 && x < 104.5 && z > 95.5 && z < 104.5 ? 0.0 : 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(80.0f, 0.0f, 0.0f), true);
	MakeTerrain(scene, Shape::Level, 1);
	MaterialAsset* red = LoadMaterial("Red.mat", Guid::FromString(LIT_SHADER_ID),
									  "\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [1, 0.1, 0.1, 1] }");
	ASSERT_NE(red, nullptr);
	Handle<Reference> floor = SceneSystem::CreateObject("Floor", scene)->AddComponent<Reference>();
	floor->material = Handle<MaterialAsset>(red);
	floor->triangles = Floor(-20.0f, 30.0f);
	for (MeshVertex& vertex : floor->triangles) {
		vertex.position = vertex.position + Vec3(100.0f, 0.0f, 100.0f);
	}
	SceneSystem::EndFrame();
	const Vec3 eye(100.0f, 30.0f, 100.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 32.0f);
	ASSERT_TRUE(SettleLayers(target, desc));

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(target, desc, pixels, size));
	const Color32 throughHole = ReadAt(pixels, size, desc, Vec3(100.0f, 0.0f, 100.0f));
	const Color32 ground = ReadAt(pixels, size, desc, Vec3(90.0f, 0.0f, 90.0f));
	EXPECT_GT(throughHole.r, throughHole.g + 40);
	EXPECT_LT(ground.r, ground.g + 30);

	const Vec2 holePixel = PixelOf(desc, size, Vec3(100.0f, 0.0f, 100.0f));
	const Vec2 groundPixel = PixelOf(desc, size, Vec3(90.0f, 0.0f, 90.0f));
	const ViewPick inHole{Vec2I(static_cast<i32>(std::lround(holePixel.x)), static_cast<i32>(std::lround(holePixel.y))), 1};
	const ViewPick onGround{Vec2I(static_cast<i32>(std::lround(groundPixel.x)), static_cast<i32>(std::lround(groundPixel.y))), 2};
	ViewDesc picking = desc;
	picking.pick = &inHole;
	RenderSystem::SubmitView(target, picking);
	RenderSystem::RenderAll();
	picking.pick = &onGround;
	RenderSystem::SubmitView(target, picking);
	RenderSystem::RenderAll();
	PickAnswer answers[2];
	u32 taken = 0;
	for (u32 frame = 0; frame < 2 * RHI::FRAMES_IN_FLIGHT && taken < 2; ++frame) {
		while (taken < 2 && RenderSystem::TakePickAnswer(target, answers[taken])) {
			++taken;
		}
		if (taken < 2) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
		}
	}
	ASSERT_EQ(taken, 2u);
	EXPECT_EQ(answers[0].tag, 1u);
	EXPECT_EQ(answers[0].object, floor->GetOwner());
	EXPECT_EQ(answers[1].tag, 2u);
	EXPECT_EQ(answers[1].object, _terrain->GetOwner());

	const Vec3 below(100.0f, -5.0f, 100.0f);
	const ViewDesc under = LookingDown(below, 32.0f);
	ASSERT_TRUE(Draw(target, under, pixels, size));
	const Color32 lit = ReadAt(pixels, size, under, Vec3(100.0f, -20.0f, 100.0f));
	const Color32 shaded = ReadAt(pixels, size, under, Vec3(86.0f, -20.0f, 100.0f));
	EXPECT_GT(lit.r, shaded.r + 30);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainHoleTest, OutlineIsTheHalfLine) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[0] = 1.0;
		return x < 99.75 ? 1.0 : 0.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(99.5f, 30.0f, 100.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 8.0f);
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(target, desc, pixels, size));
	RenderSystem::DestroyViewTarget(target);

	f32 outline = 0.0f;
	for (f32 x = 96.0f; x <= 103.0f; x += 1.0f / 32.0f) {
		const Color32 color = ReadAt(pixels, size, desc, Vec3(x, 0.0f, 100.0f));
		if (color.r < 8 && color.g < 8 && color.b < 8) {
			outline = x;
			break;
		}
	}
	EXPECT_NEAR(outline, 99.5f, 0.2f);
	const Color32 inside = ReadAt(pixels, size, desc, Vec3(96.5f, 0.0f, 100.0f));
	const Color32 edge = ReadAt(pixels, size, desc, Vec3(99.2f, 0.0f, 100.0f));
	EXPECT_GT(inside.g, 20u);
	EXPECT_NEAR(static_cast<i32>(edge.r), static_cast<i32>(inside.r), 4);
	EXPECT_NEAR(static_cast<i32>(edge.g), static_cast<i32>(inside.g), 4);
	EXPECT_NEAR(static_cast<i32>(edge.b), static_cast<i32>(inside.b), 4);
}

#endif
