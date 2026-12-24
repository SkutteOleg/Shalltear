#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"
#include "TerrainShaders.h"

using namespace Shalltear;
using namespace TerrainTest;

class TerrainLayerTest : public TerrainRenderFixture {
protected:
	bool Render(const Vec3& eye, const ViewDesc& desc, Vec2I targetSize, Vector<u8>& pixels, Vec2I& size) {
		if (!Settle(eye)) {
			return false;
		}
		const ViewTargetId target = RenderSystem::CreateViewTarget(targetSize);
		if (target == INVALID_VIEW_TARGET) {
			return false;
		}
		const bool read = SettleLayers(target, desc) && RenderSystem::ReadbackViewTarget(target, pixels, size);
		RenderSystem::DestroyViewTarget(target);
		return read;
	}

	static bool RenderAgain(ViewTargetId target, const ViewDesc& desc, Vector<u8>& pixels, Vec2I& size) {
		for (u32 frame = 0; frame < 2; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
		}
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	}

	static Vec3 Normalized(const Color32& color) {
		const f32 top = std::max({static_cast<f32>(color.r), static_cast<f32>(color.g), static_cast<f32>(color.b), 1.0f});
		return Vec3(static_cast<f32>(color.r) / top, static_cast<f32>(color.g) / top, static_cast<f32>(color.b) / top);
	}

	static i32 Difference(const Color32& a, const Color32& b) {
		return std::max({std::abs(static_cast<i32>(a.r) - static_cast<i32>(b.r)), std::abs(static_cast<i32>(a.g) - static_cast<i32>(b.g)),
						 std::abs(static_cast<i32>(a.b) - static_cast<i32>(b.b))});
	}

	bool FillSlice(TerrainImpl::LayerKind kind, u8 slot, const Color32& texel) {
		const TerrainImpl::LayerPool& layers = Runtime()->GetPools()->GetLayers();
		const TextureAsset* array = layers.GetArray(kind);
		const RHI::Format format = layers.GetFormats().Of(kind);
		if (!array || (format != RHI::Format::RGBA8Unorm && format != RHI::Format::RGBA8SRGB)) {
			return false;
		}
		const u32 side = layers.GetSide();
		for (u32 mip = 0; mip < TerrainImpl::LayerMipCount(side); ++mip) {
			const u32 mipSide = std::max(side >> mip, 1u);
			Vector<u8> bytes{GetMemoryResource(MemTag::Graphics)};
			for (u32 at = 0; at < mipSide * mipSide; ++at) {
				bytes.insert(bytes.end(), {texel.r, texel.g, texel.b, texel.a});
			}
			RenderSystem::GetDevice()->UploadTexture(array->texture, bytes, mip, slot);
		}
		return true;
	}
};

TEST_F(TerrainLayerTest, TwoLayersMeetAtAKnownEdge) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(220, 20, 20, 255));
	AddLayer(Color32(20, 20, 220, 255));
	_weightCount = 2;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[x < 99.75 ? 0 : 1] = 1.0;
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(99.5f, 30.0f, 100.0f);
	const ViewDesc desc = LookingDown(eye, 8.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {64, 64}, pixels, size));

	EXPECT_NEAR(RedBlueCrossing(pixels, size, desc, 96.5f, 102.5f, 100.0f), 99.5f, 0.2f);
	const Color32 red = ReadAt(pixels, size, desc, Vec3(97.0f, 0.0f, 100.0f));
	const Color32 blue = ReadAt(pixels, size, desc, Vec3(102.0f, 0.0f, 100.0f));
	EXPECT_GT(red.r, red.b + 40);
	EXPECT_GT(blue.b, blue.r + 40);
}

TEST_F(TerrainLayerTest, EightLayersOnAPage) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	const Color32 colors[8] = {Color32(200, 20, 20, 255), Color32(20, 200, 20, 255), Color32(20, 20, 200, 255), Color32(200, 200, 20, 255),
							   Color32(200, 20, 200, 255), Color32(20, 200, 200, 255), Color32(200, 200, 200, 255), Color32(200, 100, 20, 255)};
	for (const Color32& color : colors) {
		AddLayer(color);
	}
	_weightCount = 8;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[static_cast<size_t>(std::clamp(std::floor(x / 32.0), 0.0, 7.0))] = 1.0;
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false, 0.5f);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(128.0f, 100.0f, 128.0f);
	ViewDesc desc = LookingDown(eye, 256.0f);
	desc.tonemap = false;
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {128, 128}, pixels, size));

	u32 slot = 0;
	ASSERT_TRUE(Runtime()->GetStore().GetSlot(TerrainImpl::PageKey{0, 0, 0}, slot));
	EXPECT_NE(Runtime()->GetPools()->GetTableRecord(slot).flags & TerrainImpl::PAGE_RECORD_WIDE, 0u);
	for (u32 stripe = 0; stripe < 8; ++stripe) {
		const Vec3 drawn = Normalized(ReadAt(pixels, size, desc, Vec3(16.0f + 32.0f * static_cast<f32>(stripe), 0.0f, 128.0f)));
		u32 nearest = 0;
		f32 best = 1e9f;
		for (u32 layer = 0; layer < 8; ++layer) {
			const f32 distance = (Normalized(colors[layer]) - drawn).Length();
			if (distance < best) {
				best = distance;
				nearest = layer;
			}
		}
		EXPECT_EQ(nearest, stripe);
	}
}

TEST_F(TerrainLayerTest, PalettesMergeInAFadeBand) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(220, 20, 20, 255));
	AddLayer(Color32(20, 220, 20, 255));
	_weightCount = 2;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		const bool mixed = x >= 0.0 && x < 256.0;
		weights[0] = mixed ? 0.25 : 1.0;
		weights[1] = mixed ? 0.75 : 0.0;
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 2);
	TerrainImpl::TerrainAccess::SetFullResolutionDistance(*_terrain, 32.0f);
	const Vec3 eye(128.0f, 4.0f, 8.0f);
	ViewDesc desc = LookingDown(eye, 16.0f);
	desc.projection = Mat4::OrthographicReverseZ(-120.0f, 120.0f, -8.0f, 8.0f, 0.5f, 100.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {256, 16}, pixels, size));

	u32 fine = 0;
	u32 coarse = 0;
	ASSERT_TRUE(Runtime()->GetStore().GetSlot(TerrainImpl::PageKey{0, 0, 0}, fine));
	ASSERT_TRUE(Runtime()->GetStore().GetSlot(TerrainImpl::PageKey{0, 0, 1}, coarse));
	const u32 finePalette = Runtime()->GetPools()->GetTableRecord(fine).palette;
	const u32 coarsePalette = Runtime()->GetPools()->GetTableRecord(coarse).palette;
	EXPECT_EQ(finePalette & 0xFFu, (coarsePalette >> 8) & 0xFFu);
	EXPECT_EQ((finePalette >> 8) & 0xFFu, coarsePalette & 0xFFu);

	const Color32 reference = ReadAt(pixels, size, desc, Vec3(128.0f, 0.0f, 8.0f));
	EXPECT_GT(reference.g, reference.r + 20);
	for (f32 x = 12.0f; x <= 244.0f; x += 2.0f) {
		const Color32 drawn = ReadAt(pixels, size, desc, Vec3(x, 0.0f, 8.0f));
		EXPECT_NEAR(static_cast<i32>(drawn.r), static_cast<i32>(reference.r), 4) << "at x " << x;
		EXPECT_NEAR(static_cast<i32>(drawn.g), static_cast<i32>(reference.g), 4) << "at x " << x;
	}
}

TEST_F(TerrainLayerTest, FarColorIsTheNearAverage) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	TerrainLayer* layer = AddLayer(Color32(255, 255, 255, 255));
	layer->color = Handle<TextureAsset>(MakeLayerTexture({64, 64}, true, [](i32 x, i32 y) {
		return ((x / 8 + y / 8) & 1) != 0 ? Color32(240, 200, 120, 255) : Color32(10, 30, 60, 255);
	}));
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	TerrainImpl::TerrainAccess::SetLayerDistance(*_terrain, 60.0f);
	const Vec3 eye(80.0f, 30.0f, 0.0f);
	ViewDesc desc = LookingDown(eye, 8.0f);
	desc.projection = Mat4::OrthographicReverseZ(-80.0f, 80.0f, -4.0f, 4.0f, 0.5f, 100.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {128, 8}, pixels, size));

	const Color32 near = ReadAt(pixels, size, desc, Vec3(80.0f, 0.0f, 0.0f));
	EXPECT_GT(near.r, 20u);
	const f32 places[] = {5.0f, 15.0f, 35.0f, 125.0f, 145.0f, 155.0f};
	for (const f32 x : places) {
		const Color32 far = ReadAt(pixels, size, desc, Vec3(x, 0.0f, 0.0f));
		EXPECT_NEAR(static_cast<i32>(far.r), static_cast<i32>(near.r), 4) << "at x " << x;
		EXPECT_NEAR(static_cast<i32>(far.g), static_cast<i32>(near.g), 4) << "at x " << x;
		EXPECT_NEAR(static_cast<i32>(far.b), static_cast<i32>(near.b), 4) << "at x " << x;
	}
}

TEST_F(TerrainLayerTest, HeightTransitionMovesAnEdge) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(220, 20, 20, 255), MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(0, 255, 255, 255); }));
	AddLayer(Color32(20, 20, 220, 255), MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(0, 255, 0, 255); }));
	_weightCount = 2;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[0] = std::clamp((104.0 - x) / 8.0, 0.0, 1.0);
		weights[1] = 1.0 - weights[0];
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(102.0f, 30.0f, 100.0f);
	const ViewDesc desc = LookingDown(eye, 16.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAgain(target, desc, pixels, size));
	const f32 byWeight = RedBlueCrossing(pixels, size, desc, 95.0f, 109.0f, 100.0f);

	TerrainImpl::TerrainAccess::SetHeightTransition(*_terrain, 0.25f);
	ASSERT_TRUE(RenderAgain(target, desc, pixels, size));
	const f32 byHeight = RedBlueCrossing(pixels, size, desc, 95.0f, 109.0f, 100.0f);
	RenderSystem::DestroyViewTarget(target);

	EXPECT_NEAR(byWeight, 100.0f, 0.5f);
	EXPECT_GT(byHeight, byWeight + 2.0f);
	EXPECT_LT(byHeight, 105.0f);
}

TEST_F(TerrainLayerTest, ProjectedLayerOnACliff) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	TerrainLayer* layer = AddLayer(Color32(255, 255, 255, 255));
	layer->color = Handle<TextureAsset>(MakeLayerTexture({64, 64}, true, [](i32, i32 y) {
		return ((y / 16) & 1) != 0 ? Color32(220, 20, 20, 255) : Color32(20, 220, 20, 255);
	}));
	layer->size = Vec2(16.0f, 16.0f);
	layer->triplanar = true;
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(30.0f, 90.0f, 0.0f), false);
	AddSun(scene, Vec3(30.0f, -90.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Cliff, 1);
	const Vec3 eye(70.0f, 20.0f, 100.0f);
	ViewDesc desc = Looking(eye, Vec3(100.0f, 20.0f, 100.0f), 30.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ASSERT_TRUE(SettleLayers(target, desc));

	const auto flips = [&](Vector<u8>& pixels, Vec2I size) {
		u32 count = 0;
		bool previous = false;
		for (i32 row = 4; row < size.y - 4; ++row) {
			const Color32 color = Read(pixels, size, size.x / 2, row);
			const bool red = color.r > color.g;
			count += row > 4 && red != previous ? 1u : 0u;
			previous = red;
		}
		return count;
	};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAgain(target, desc, pixels, size));
	const u32 projected = flips(pixels, size);
	layer->triplanar = false;
	ASSERT_TRUE(RenderAgain(target, desc, pixels, size));
	const u32 ground = flips(pixels, size);
	RenderSystem::DestroyViewTarget(target);

	EXPECT_GE(projected, 3u);
	EXPECT_LE(ground, 1u);
}

TEST_F(TerrainLayerTest, EngineDefaultLayerDraws) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Asset* loaded = AssetDatabase::LoadAssetByGuid(TerrainImpl::DefaultLayer);
	ASSERT_NE(loaded, nullptr);
	ASSERT_EQ(loaded->GetAssetTypeId(), TerrainLayer::GetReflectType()->name);
	TerrainLayer* layer = static_cast<TerrainLayer*>(loaded);
	EXPECT_NE(layer->color.Get(), nullptr);
	EXPECT_NE(layer->normal.Get(), nullptr);
	EXPECT_NE(layer->mask.Get(), nullptr);
	AddLayer(Color32(220, 20, 20, 255));
	_asset->layers.push_back(Handle<TerrainLayer>(layer));
	_weightCount = 2;
	_weights = [](f64, f64, std::span<f64> weights) {
		weights[1] = 1.0;
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(2.0f, 10.0f, 1.0f);
	const ViewDesc desc = LookingDown(eye, 4.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {64, 64}, pixels, size));

	const Color32 first = ReadAt(pixels, size, desc, Vec3(0.5f, 0.0f, 0.5f));
	const Color32 second = ReadAt(pixels, size, desc, Vec3(1.5f, 0.0f, 0.5f));
	EXPECT_GT(first.g, first.b);
	EXPECT_GT(second.g, second.b);
	EXPECT_GT(static_cast<i32>(first.g), static_cast<i32>(second.g) + 6);
}

TEST_F(TerrainLayerTest, PageWaitsForItsLayer) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	AddLayer(Color32(220, 20, 20, 255));
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(100.0f, 30.0f, 100.0f);
	const ViewDesc desc = LookingDown(eye, 16.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({16, 16});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	u32 slot = 0;
	ASSERT_TRUE(Runtime()->GetStore().GetSlot(TerrainImpl::PageKey{0, 0, 0}, slot));

	RenderSystem::SubmitView(target, desc);
	RenderSystem::RenderAll();
	EXPECT_EQ(Runtime()->GetPools()->GetTableRecord(slot).dataSlice, TerrainImpl::NO_PAGE_DATA);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(target, pixels, size));
	const Color32 waiting = Read(pixels, size, 8, 8);

	ASSERT_TRUE(SettleLayers(target, desc));
	EXPECT_EQ(Runtime()->GetPools()->GetTableRecord(slot).dataSlice, slot);
	ASSERT_TRUE(RenderAgain(target, desc, pixels, size));
	const Color32 ready = Read(pixels, size, 8, 8);
	RenderSystem::DestroyViewTarget(target);

	EXPECT_LT(waiting.r, waiting.g + 30);
	EXPECT_GT(ready.r, ready.g + 60);
}

TEST_F(TerrainLayerTest, MissingMapsDrawAsTheirSlices) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	const Color32 stone(150, 140, 130, 255);
	TerrainLayer* flat = AddLayer(stone);
	flat->normal = Handle<TextureAsset>(MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(128, 128, 255, 255); }));
	flat->mask = Handle<TextureAsset>(MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(255, 255, 128, 255); }));
	AddLayer(stone);
	TerrainLayer* tilted = AddLayer(stone);
	tilted->normal = Handle<TextureAsset>(MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(230, 128, 190, 255); }));
	TerrainLayer* matte = AddLayer(stone);
	matte->mask = Handle<TextureAsset>(MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(0, 255, 128, 255); }));
	for (TerrainLayer* layer : _layers) {
		layer->metallic = 0.5f;
		layer->smoothness = 0.5f;
	}
	_weightCount = 4;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[static_cast<size_t>(std::clamp(std::floor(x / 8.0), 0.0, 3.0))] = 1.0;
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(16.0f, 30.0f, 16.0f);
	const ViewDesc desc = LookingDown(eye, 32.0f);
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Render(eye, desc, {64, 64}, pixels, size));

	Color32 stripes[4];
	for (u32 stripe = 0; stripe < 4; ++stripe) {
		stripes[stripe] = ReadAt(pixels, size, desc, Vec3(4.0f + 8.0f * static_cast<f32>(stripe), 0.0f, 16.0f));
	}
	EXPECT_LE(Difference(stripes[0], stripes[1]), 1);
	EXPECT_GT(Difference(stripes[2], stripes[1]), 4);
	EXPECT_GT(Difference(stripes[3], stripes[1]), 4);
}

TEST_F(TerrainLayerTest, MissingMapsAreNotSampled) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	TerrainLayer* layer = AddLayer(Color32(255, 255, 255, 255));
	layer->color = {};
	layer->tint = Color(0.8f, 0.5f, 0.25f, 1.0f);
	layer->metallic = 0.5f;
	layer->smoothness = 0.5f;
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Level, 1);
	const Vec3 eye(100.0f, 30.0f, 100.0f);
	const ViewDesc desc = LookingDown(eye, 16.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({32, 32});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ASSERT_TRUE(SettleLayers(target, desc));
	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderAgain(target, desc, before, size));

	const u8 slot = Runtime()->GetPools()->GetLayers().GetSlot(0);
	ASSERT_NE(slot, TerrainImpl::NO_LAYER_SLOT);
	ASSERT_TRUE(FillSlice(TerrainImpl::LayerKind::Color, slot, Color32(0, 0, 0, 255)));
	ASSERT_TRUE(FillSlice(TerrainImpl::LayerKind::Normal, slot, Color32(255, 128, 128, 255)));
	ASSERT_TRUE(FillSlice(TerrainImpl::LayerKind::Mask, slot, Color32(0, 0, 0, 0)));
	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderAgain(target, desc, after, size));
	RenderSystem::DestroyViewTarget(target);

	const Color32 middle = Read(before, size, 16, 16);
	EXPECT_GT(middle.r, middle.b + 20);
	i32 largest = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			largest = std::max(largest, Difference(Read(before, size, x, y), Read(after, size, x, y)));
		}
	}
	EXPECT_LE(largest, 1);
}

#endif
