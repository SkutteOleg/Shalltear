#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "Checkout.h"
#include "TerrainRenderFixture.h"

#include <fstream>
#include <sstream>

using namespace Shalltear;
using namespace TerrainTest;

SLT_REGISTER_TYPE(TerrainTest::Reference)

class TerrainDrawTest : public TerrainRenderFixture {};

TEST_F(TerrainDrawTest, DrawsOncePerPass) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, 120.0f, 200.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 400.0f);

	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	const u32 withTerrain = RenderSystem::GetStats().drawCalls;
	terrain->GetOwner()->SetActive(false);
	SceneSystem::EndFrame();
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	const u32 without = RenderSystem::GetStats().drawCalls;
	EXPECT_EQ(withTerrain, without + 1);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, LitTerrainMatchesAtTexels) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 eye(8.0f, 60.0f, 4.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 32.0f);

	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID),
									   "\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Ridge, -16, -16, 48);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));

	const i32 texels[3][2] = {{8, 32}, {32, 32}, {56, 32}};
	for (const auto& texel : texels) {
		const size_t index = (static_cast<size_t>(texel[1]) * size.x + texel[0]) * 4;
		for (u32 channel = 0; channel < 3; ++channel) {
			EXPECT_NEAR(static_cast<i32>(drawn[index + channel]), static_cast<i32>(expected[index + channel]), 6)
				<< "texel " << texel[0] << ", " << texel[1] << " channel " << channel;
		}
		EXPECT_GT(drawn[index], 10u);
	}
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, DepthMatchesTheFixture) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	MakeTerrain(scene, Shape::Model, 1);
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

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID), "\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Model, 270, 170, 60);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));

	u8 lowest = 255;
	u8 highest = 0;
	for (u32 row = 0; row < 3; ++row) {
		for (u32 column = 0; column < 3; ++column) {
			const size_t index = (static_cast<size_t>(12 + row * 20) * size.x + 12 + column * 20) * 4;
			EXPECT_NEAR(static_cast<i32>(drawn[index]), static_cast<i32>(expected[index]), 3) << "pixel " << 12 + column * 20 << ", " << 12 + row * 20;
			lowest = std::min(lowest, expected[index]);
			highest = std::max(highest, expected[index]);
		}
	}
	EXPECT_GT(highest, lowest);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, PickedAndOutlinedAsOneRenderer) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(0.0f, 300.0f, 0.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);

	const auto redTexels = [](const Vector<u8>& pixels) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += pixels[at] > 200 && pixels[at + 1] < 60 && pixels[at + 2] < 60 ? 1u : 0u;
		}
		return count;
	};
	const ViewOutline outline{terrain->GetOwner(), Color32(255, 0, 0, 255)};
	const auto render = [&](bool outlined, const ViewPick* pick, Vector<u8>& pixels) {
		ViewDesc desc = LookingDown(eye, 4000.0f);
		desc.tonemap = false;
		if (outlined) {
			desc.outlines = {&outline, 1};
			desc.outlineWidth = 3.0f;
		}
		desc.pick = pick;
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
		Vec2I size{};
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	};

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(render(false, nullptr, pixels));
	EXPECT_EQ(redTexels(pixels), 0u);
	ASSERT_TRUE(render(true, nullptr, pixels));
	EXPECT_GT(redTexels(pixels), 30u);

	const ViewPick middle{Vec2I(32, 32), 1};
	const ViewPick corner{Vec2I(1, 1), 2};
	ASSERT_TRUE(render(false, &middle, pixels));
	ASSERT_TRUE(render(false, &corner, pixels));
	PickAnswer answers[2];
	u32 taken = 0;
	for (u32 frame = 0; frame < 2 * RHI::FRAMES_IN_FLIGHT && taken < 2; ++frame) {
		while (taken < 2 && RenderSystem::TakePickAnswer(target, answers[taken])) {
			++taken;
		}
		if (taken < 2) {
			ASSERT_TRUE(render(false, nullptr, pixels));
		}
	}
	ASSERT_EQ(taken, 2u);
	EXPECT_EQ(answers[0].tag, 1u);
	EXPECT_EQ(answers[0].object, terrain->GetOwner());
	EXPECT_EQ(answers[1].tag, 2u);
	EXPECT_FALSE(answers[1].object.IsValid());
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, NormalsShadeASlope) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Slope, 1);
	const Vec3 eye(100.0f, 300.0f, 60.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 32.0f);
	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID),
									   "\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Slope, 80, 40, 40);
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));

	for (u32 row = 0; row < 3; ++row) {
		for (u32 column = 0; column < 3; ++column) {
			const size_t index = (static_cast<size_t>(12 + row * 20) * size.x + 12 + column * 20) * 4;
			for (u32 channel = 0; channel < 3; ++channel) {
				EXPECT_NEAR(static_cast<i32>(drawn[index + channel]), static_cast<i32>(expected[index + channel]), 3)
					<< "pixel " << 12 + column * 20 << ", " << 12 + row * 20 << " channel " << channel;
			}
		}
	}
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, DataFadesToTheParent) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_tilt = 0.2;
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 2);
	TerrainImpl::TerrainAccess::SetFullResolutionDistance(*_terrain, 32.0f);
	const Vec3 eye(8.0f, 4.0f, 8.0f);
	ASSERT_TRUE(Settle(eye));
	constexpr i32 WIDTH = 256;
	const ViewTargetId target = RenderSystem::CreateViewTarget({WIDTH, 16});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc desc = LookingDown(eye, 16.0f);
	desc.projection = Mat4::OrthographicReverseZ(-400.0f, 0.0f, -8.0f, 8.0f, 0.5f, 100.0f);
	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	for (u32 frame = 0; frame < 2; ++frame) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
	}
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	i32 largest = 0;
	i32 at = 0;
	for (i32 x = 0; x + 1 < WIDTH - 2; ++x) {
		const i32 step = std::abs(static_cast<i32>(drawn[(8 * static_cast<size_t>(size.x) + x + 1) * 4]) -
								  static_cast<i32>(drawn[(8 * static_cast<size_t>(size.x) + x) * 4]));
		if (step > largest) {
			largest = step;
			at = x;
		}
	}
	const i32 change = std::abs(static_cast<i32>(drawn[(8 * static_cast<size_t>(size.x) + 2) * 4]) -
								static_cast<i32>(drawn[(8 * static_cast<size_t>(size.x) + WIDTH - 3) * 4]));
	EXPECT_GT(change, 12);
	EXPECT_LE(largest, 4) << "at pixel " << at;
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDrawTest, ProjectShaderIsFlatShaded) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, engine shaders or shader compiler";
	}
	const std::filesystem::path fixture = Checkout::Find("Source/Tests/Fixtures/Terrain/FlatTerrain.hlsl");
	ASSERT_FALSE(fixture.empty());
	std::ifstream file(fixture, std::ios::binary);
	std::stringstream text;
	text << file.rdbuf();
	WriteProjectFile("FlatTerrain.hlsl", text.str());
	Asset* shader = AssetDatabase::LoadAsset(Path("project://FlatTerrain.hlsl"));
	ASSERT_NE(shader, nullptr);
	MaterialAsset* flat = LoadMaterial("Flat.mat", shader->assetId, "\t\"floats\": { \"roughness\": 0.9 },\n\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(flat, nullptr);

	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Cliff, 1);
	TerrainImpl::TerrainAccess::SetMaterial(*_terrain, Handle<MaterialAsset>(flat));
	const Vec3 eye(100.0f, 60.0f, 100.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	const ViewDesc desc = LookingDown(eye, 8.0f);
	Vector<u8> drawn{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	for (u32 frame = 0; frame < 2; ++frame) {
		RenderSystem::SubmitView(target, desc);
		RenderSystem::RenderAll();
	}
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, drawn, size));

	MaterialAsset* gray = LoadMaterial("Gray.mat", Guid::FromString(LIT_SHADER_ID),
									   "\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [0.5, 0.5, 0.5, 1] }");
	ASSERT_NE(gray, nullptr);
	_terrain->GetOwner()->SetActive(false);
	Handle<Reference> reference = SceneSystem::CreateObject("Reference", scene)->AddComponent<Reference>();
	reference->material = Handle<MaterialAsset>(gray);
	reference->triangles = Triangles(ModelGrid(), Shape::Cliff, 94, 94, 12);
	for (size_t first = 0; first + 2 < reference->triangles.size(); first += 3) {
		MeshVertex* corners = reference->triangles.data() + first;
		Vec3 face = Vec3::Cross(corners[1].position - corners[0].position, corners[2].position - corners[0].position).Normalized();
		face = face.y < 0.0f ? -face : face;
		for (u32 corner = 0; corner < 3; ++corner) {
			corners[corner].normal = face;
		}
	}
	SceneSystem::EndFrame();
	Vector<u8> expected{GetMemoryResource(MemTag::Graphics)};
	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, expected, size));
	RenderSystem::DestroyViewTarget(target);

	u32 differing = 0;
	std::ostringstream seen;
	const Color32 first = ReadAt(drawn, size, desc, Vec3(97.3f, 0.0f, 99.2f));
	for (i32 cell = 97; cell <= 102; ++cell) {
		const Vec3 points[2] = {Vec3(static_cast<f32>(cell) + 0.3f, 0.0f, 99.2f), Vec3(static_cast<f32>(cell) + 0.7f, 0.0f, 99.8f)};
		for (const Vec3& point : points) {
			const Color32 terrain = ReadAt(drawn, size, desc, point);
			const Color32 face = ReadAt(expected, size, desc, point);
			EXPECT_NEAR(static_cast<i32>(terrain.r), static_cast<i32>(face.r), 6) << "at " << point.x << ", " << point.z;
			seen << point.x << ": " << static_cast<i32>(terrain.r) << " and " << static_cast<i32>(face.r) << ", ";
			differing += std::abs(static_cast<i32>(terrain.r) - static_cast<i32>(first.r)) > 8 ? 1u : 0u;
		}
	}
	EXPECT_GT(differing, 0u) << seen.str();
}

#endif
