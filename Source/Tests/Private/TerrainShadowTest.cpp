#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Graphics/ShadowReuse.h"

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

TEST_F(TerrainShadowTest, StillGroundReusesShadowMaps) {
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

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	const auto settle = [&] {
		for (u32 frame = 0; frame < 16; ++frame) {
			EXPECT_TRUE(RenderTo(target, desc, pixels, size));
		}
		EXPECT_EQ(RenderSystem::GetStats().shadowMapsRendered, 0u);
		EXPECT_GT(RenderSystem::GetStats().shadowMapsReused, 0u);
	};
	const auto expectShown = [&](const char* change, u32 visible) {
		SCOPED_TRACE(change);
		const Vector<u8> before = pixels;
		EXPECT_TRUE(RenderTo(target, desc, pixels, size));
		EXPECT_GT(RenderSystem::GetStats().shadowMapsRendered, 0u);
		const Vector<u8> shown = pixels;
		GraphicsInternal::SetShadowMapReuse(false);
		EXPECT_TRUE(RenderTo(target, desc, pixels, size));
		GraphicsInternal::SetShadowMapReuse(true);
		EXPECT_EQ(shown, pixels);
		u32 differing = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			differing += before[at] != pixels[at] || before[at + 1] != pixels[at + 1] || before[at + 2] != pixels[at + 2] ? 1u : 0u;
		}
		EXPECT_GE(differing, visible);
		settle();
	};
	settle();

	TerrainImpl::TerrainPools* pools = Runtime()->GetPools();
	ASSERT_NE(pools, nullptr);
	desc.view = Mat4::LookAt(eye + Vec3(2.0f, 0.0f, 0.0f), eye + Vec3(2.0f, -1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
	desc.cameraPosition = eye + Vec3(2.0f, 0.0f, 0.0f);
	expectShown("camera", 100);
	terrain->GetOwner()->SetLocalPosition(Vec3(4.0f, 0.0f, 0.0f));
	expectShown("position", 100);
	TerrainImpl::TerrainAccess::SetPixelError(*terrain, 16.0f);
	expectShown("pixel error", 0);
	const std::vector<u8> flat(static_cast<size_t>(TerrainImpl::HEIGHT_RANGE) * pools->GetSlotCount(), 0x80);
	RenderSystem::GetDevice()->UploadBuffer(pools->GetHeights(), flat);
	expectShown("heights", 100);

	ProceduralLODView lod;
	lod.scale = 1000.0f;
	const auto revisionAt = [&](f32 x, f32 texel) {
		lod.origin = Vec3(x, 0.0f, 0.0f);
		return terrain->GetCasterRevision(lod, texel);
	};
	const u64 revision = revisionAt(0.0f, 0.05f);
	EXPECT_NE(revision, 0u);
	EXPECT_EQ(revisionAt(0.0f, 0.05f), revision);
	EXPECT_EQ(revisionAt(0.05f, 0.05f), revision);
	EXPECT_NE(revisionAt(0.05f, 0.005f), revisionAt(0.0f, 0.005f));
	EXPECT_NE(revisionAt(0.001f, 0.0f), revisionAt(0.0f, 0.0f));
	EXPECT_NE(revisionAt(50.0f, 0.05f), revision);
	TerrainImpl::TerrainAccess::SetPixelError(*terrain, 2.0f);
	const u64 finer = revisionAt(0.0f, 0.05f);
	EXPECT_NE(finer, revision);
	EXPECT_EQ(revisionAt(0.5f, 0.05f), finer);
	terrain->GetOwner()->SetLocalPosition(Vec3(5.0f, 0.0f, 0.0f));
	EXPECT_NE(revisionAt(0.0f, 0.05f), finer);
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainShadowTest, ProjectGroundReusesWhenStill) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "dxcompiler.dll unavailable";
	}
	WriteProjectFile("Ground.hlsl", GROUND_SHADER);
	WriteProjectFile("Swaying.hlsl", str("#define SWAYS\n") + GROUND_SHADER);
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(25.0f, 90.0f, 0.0f), true, 4.0f);
	Handle<Terrain> terrain = MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 eye(0.0f, 50.0f, 0.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	for (const bool sways : {false, true}) {
		SCOPED_TRACE(sways);
		const Asset* shader = AssetDatabase::LoadAsset(Path(sways ? "project://Swaying.hlsl" : "project://Ground.hlsl"));
		ASSERT_NE(shader, nullptr);
		terrain->SetMaterial(Handle<MaterialAsset>(LoadMaterial(sways ? "Swaying.mat" : "Ground.mat", shader->assetId, "")));
		u32 drawn = 0;
		for (u32 frame = 0; frame < 24; ++frame) {
			RenderSystem::SubmitView(target, LookingDown(eye, 128.0f));
			RenderSystem::RenderAll();
			drawn += frame >= 16 ? RenderSystem::GetStats().shadowMapsRendered : 0u;
		}
		EXPECT_EQ(drawn > 0, sways) << drawn << " maps drawn";
	}
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainShadowTest, WalkOverGroundReusesShadowMaps) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	constexpr u32 FRAMES = 40;
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(35.0f, 90.0f, 0.0f), true, 4.0f);
	MakeTerrain(scene, Shape::Ridge, 1);
	const Vec3 start(60.0f, 12.0f, -40.0f);
	ASSERT_TRUE(Settle(start));
	std::vector<Vector<u8>> shots[2];
	u32 drawn[2] = {};
	for (const bool reuse : {false, true}) {
		GraphicsInternal::SetShadowMapReuse(reuse);
		const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
		ASSERT_NE(target, INVALID_VIEW_TARGET);
		for (u32 frame = 0; frame < FRAMES; ++frame) {
			const Vec3 eye = start + Vec3(0.0f, 0.0f, 0.01f * static_cast<f32>(frame));
			ViewDesc desc = Looking(eye, eye + Vec3(-15.0f, -7.0f, 100.0f), 60.0f);
			desc.tonemap = false;
			Vec2I size{};
			EXPECT_TRUE(RenderTo(target, desc, shots[reuse].emplace_back(GetMemoryResource(MemTag::Graphics)), size));
			drawn[reuse] += RenderSystem::GetStats().shadowMapsRendered;
		}
		RenderSystem::DestroyViewTarget(target);
	}
	GraphicsInternal::SetShadowMapReuse(true);
	EXPECT_GE(drawn[0], FRAMES * 2);
	EXPECT_LT(drawn[1], drawn[0] / 2) << drawn[0] << " maps drawn with no reuse";
	u32 worst = 0;
	for (u32 frame = 0; frame < FRAMES; ++frame) {
		u32 differing = 0;
		for (size_t at = 0; at + 3 < shots[0][frame].size(); at += 4) {
			differing += std::abs(static_cast<i32>(shots[0][frame][at]) - static_cast<i32>(shots[1][frame][at])) > 8 ? 1u : 0u;
		}
		worst = std::max(worst, differing);
	}
	EXPECT_LE(worst, 64u);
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
