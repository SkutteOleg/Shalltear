#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Details/DetailField.h"

#include <algorithm>
#include <cmath>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr i64 SQUARE_LOW = 96;
	constexpr i64 SQUARE_HIGH = 104;
	constexpr f64 SETTLE_SECONDS = 20.0;

	ViewDesc Oblique(const Vec3& eye, const Vec3& target) {
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, target);
		desc.projection = Mat4::PerspectiveReverseZ(60.0f, 1.0f, 0.1f, 2000.0f);
		desc.cameraPosition = eye;
		desc.clearColor = Color::Black();
		return desc;
	}

	ViewDesc ObliqueFlat(const Vec3& eye, const Vec3& target, f32 width) {
		ViewDesc desc = Oblique(eye, target);
		desc.projection = Mat4::OrthographicReverseZ(-width * 0.5f, width * 0.5f, -width * 0.5f, width * 0.5f, 0.1f, 2000.0f);
		return desc;
	}

	bool IsGreen(const Color32& color) {
		return color.g > color.r + 40 && color.g > color.b + 40;
	}

	u32 CountGreen(const Vector<u8>& pixels) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += IsGreen(Color32(pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3])) ? 1u : 0u;
		}
		return count;
	}

} // anonymous namespace

class TerrainDetailDrawTest : public TerrainRenderFixture {
protected:
	void TearDown() override {
		_terrain = {};
		SceneSystem::Terminate();
		SceneSystem::Initialize();
		if (_drawnTexture) {
			_drawnTexture->NotifyUnloaded();
			Delete(_drawnTexture);
			_drawnTexture = nullptr;
		}
		TerrainRenderFixture::TearDown();
	}

	void PaintSquare() {
		_details = [](u16, i64 x, i64 z) {
			const bool inside = x >= SQUARE_LOW && x <= SQUARE_HIGH && z >= SQUARE_LOW && z <= SQUARE_HIGH;
			return inside ? u8{255} : u8{0};
		};
		_detailKinds = 1;
	}

	void AddGrass(TextureAsset* texture, f32 density) {
		if (!_asset) {
			_asset = New<TerrainAsset>(MemTag::Asset);
		}
		TerrainDetail detail;
		detail.mode = TerrainDetailMode::Grass;
		detail.texture = Handle<TextureAsset>(texture);
		detail.density = density;
		detail.minWidth = 0.15f;
		detail.maxWidth = 0.15f;
		detail.minHeight = 0.5f;
		detail.maxHeight = 0.5f;
		detail.healthyColor = Color(0.05f, 1.0f, 0.05f, 1.0f);
		detail.dryColor = detail.healthyColor;
		detail.bending = 0.0f;
		detail.seed = 11;
		_asset->details.push_back(detail);
	}

	TextureAsset* White() {
		return MakeLayerTexture({4, 4}, true, [](i32, i32) { return Color32(255, 255, 255, 255); });
	}

	bool Start(Handle<Scene> scene, const Vec3& eye, f32 distance) {
		AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
		MakeTerrain(scene, Shape::Level, 1);
		_terrain->SetDetailDistance(distance);
		_terrain->SetWindBending(0.0f);
		return Settle(eye);
	}

	bool SettleDetails(ViewTargetId target, const ViewDesc& desc) {
		for (u32 frame = 0; frame < 3; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		}
		return TerrainImpl::TerrainAccess::FinishDetails(*_terrain, SETTLE_SECONDS) && _terrain->GetDetailInstanceCount() > 0;
	}

	bool Draw(ViewTargetId target, const ViewDesc& desc, Vector<u8>& pixels, Vec2I& size) {
		for (u32 frame = 0; frame < 2; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
			TerrainImpl::TerrainAccess::Tick(*_terrain, 0.0f);
		}
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	}

	TextureAsset* _drawnTexture = nullptr;
};

TEST_F(TerrainDetailDrawTest, PaintedSquareIsGreen) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Handle<Scene> scene = SceneSystem::CreateScene("Meadow");
	const Vec3 target(100.0f, 0.0f, 100.0f);
	const Vec3 eye(100.0f, 6.0f, 88.0f);
	ASSERT_TRUE(Start(scene, eye, 60.0f));
	const ViewTargetId view = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	const ViewDesc desc = Oblique(eye, target);
	ASSERT_TRUE(SettleLayers(view, desc));
	ASSERT_TRUE(SettleDetails(view, desc));

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	f32 left = static_cast<f32>(size.x);
	f32 right = 0.0f;
	f32 top = static_cast<f32>(size.y);
	f32 bottom = 0.0f;
	const f32 low = static_cast<f32>(SQUARE_LOW) - 1.2f;
	const f32 high = static_cast<f32>(SQUARE_HIGH) + 1.2f;
	for (const f32 x : {low, high}) {
		for (const f32 z : {low, high}) {
			for (const f32 y : {0.0f, 0.6f}) {
				const Vec2 pixel = PixelOf(desc, size, Vec3(x, y, z));
				left = std::min(left, pixel.x);
				right = std::max(right, pixel.x);
				top = std::min(top, pixel.y);
				bottom = std::max(bottom, pixel.y);
			}
		}
	}
	u32 inside = 0;
	u32 outside = 0;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const bool green = IsGreen(Read(pixels, size, x, y));
			const bool within = x >= left - 1.0f && x <= right + 1.0f && y >= top - 1.0f && y <= bottom + 1.0f;
			inside += green && within ? 1u : 0u;
			outside += green && !within ? 1u : 0u;
		}
	}
	EXPECT_GT(inside, static_cast<u32>(size.x * size.y / 50));
	EXPECT_EQ(outside, 0u);
	EXPECT_FALSE(IsGreen(ReadAt(pixels, size, desc, Vec3(93.0f, 0.0f, 100.0f))));
	RenderSystem::DestroyViewTarget(view);
}

TEST_F(TerrainDetailDrawTest, HalfDensityScaleHalvesCover) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	PaintSquare();
	AddGrass(White(), 2.0f);
	Handle<Scene> scene = SceneSystem::CreateScene("Meadow");
	const Vec3 target(100.0f, 0.0f, 100.0f);
	const Vec3 eye(100.0f, 6.0f, 88.0f);
	ASSERT_TRUE(Start(scene, eye, 60.0f));
	const ViewTargetId view = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	const ViewDesc desc = Oblique(eye, target);
	ASSERT_TRUE(SettleLayers(view, desc));
	ASSERT_TRUE(SettleDetails(view, desc));

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	const u32 full = CountGreen(pixels);
	_terrain->SetDetailDensityScale(0.5f);
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	const u32 half = CountGreen(pixels);
	_terrain->SetDetailDensityScale(0.0f);
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	const u32 none = CountGreen(pixels);
	ASSERT_GT(full, 200u);
	const f32 ratio = static_cast<f32>(half) / static_cast<f32>(full);
	EXPECT_GT(ratio, 0.35f);
	EXPECT_LT(ratio, 0.65f);
	EXPECT_EQ(none, 0u);
	RenderSystem::DestroyViewTarget(view);
}

TEST_F(TerrainDetailDrawTest, MovingOutDropsNothingAtOnce) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	PaintSquare();
	AddGrass(White(), 2.0f);
	Handle<Scene> scene = SceneSystem::CreateScene("Meadow");
	const Vec3 target(100.0f, 0.0f, 100.0f);
	const Vec3 back = Vec3(0.0f, 0.5f, -1.0f).Normalized();
	constexpr f32 DISTANCE = 30.0f;
	const Vec3 near = target + back * 12.0f;
	ASSERT_TRUE(Start(scene, near, DISTANCE));
	const ViewTargetId view = RenderSystem::CreateViewTarget({192, 192});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	ASSERT_TRUE(SettleLayers(view, ObliqueFlat(near, target, 10.0f)));
	ASSERT_TRUE(SettleDetails(view, ObliqueFlat(near, target, 10.0f)));

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(view, ObliqueFlat(near, target, 10.0f), pixels, size));
	const u32 first = CountGreen(pixels);
	ASSERT_GT(first, 200u);
	u32 previous = first;
	u32 largestDrop = 0;
	for (u32 step = 1; step <= 520; ++step) {
		const f32 reach = 12.0f + static_cast<f32>(step) * 0.05f;
		ASSERT_TRUE(Draw(view, ObliqueFlat(target + back * reach, target, 10.0f), pixels, size));
		const u32 count = CountGreen(pixels);
		largestDrop = std::max(largestDrop, previous > count ? previous - count : 0u);
		previous = count;
	}
	EXPECT_LE(static_cast<f32>(largestDrop), static_cast<f32>(first) * 0.02f);
	EXPECT_EQ(previous, 0u);
	RenderSystem::DestroyViewTarget(view);
}

TEST_F(TerrainDetailDrawTest, ClearTexelsDrawNothing) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	_drawnTexture = New<TextureAsset>(MemTag::Asset);
	_drawnTexture->size = Vec2I(4, 4);
	_drawnTexture->format = RHI::Format::RGBA8Unorm;
	_drawnTexture->storedMipLevels = 1;
	_drawnTexture->settings.sRGB = false;
	_drawnTexture->settings.generateMips = false;
	_drawnTexture->pixels.assign(4 * 4 * 4, u8{255});
	for (size_t at = 3; at < _drawnTexture->pixels.size(); at += 4) {
		_drawnTexture->pixels[at] = 0;
	}
	_drawnTexture->NotifyLoaded();
	ASSERT_TRUE(_drawnTexture->texture.IsValid());
	PaintSquare();
	AddGrass(_drawnTexture, 3.0f);
	Handle<Scene> scene = SceneSystem::CreateScene("Meadow");
	const Vec3 target(100.0f, 0.0f, 100.0f);
	const Vec3 eye(100.0f, 6.0f, 88.0f);
	ASSERT_TRUE(Start(scene, eye, 60.0f));
	const ViewTargetId view = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	const ViewDesc desc = Oblique(eye, target);
	ASSERT_TRUE(SettleLayers(view, desc));
	ASSERT_TRUE(SettleDetails(view, desc));
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	EXPECT_EQ(CountGreen(pixels), 0u);

	for (size_t at = 3; at < _drawnTexture->pixels.size(); at += 4) {
		_drawnTexture->pixels[at] = 255;
	}
	_drawnTexture->NotifyUnloaded();
	_drawnTexture->NotifyLoaded();
	ASSERT_TRUE(Draw(view, desc, pixels, size));
	EXPECT_GT(CountGreen(pixels), 200u);
	RenderSystem::DestroyViewTarget(view);
}

TEST_F(TerrainDetailDrawTest, SameMeadowAfterALoss) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Handle<Scene> scene = SceneSystem::CreateScene("Meadow");
	const Vec3 target(100.0f, 0.0f, 100.0f);
	const Vec3 eye(100.0f, 6.0f, 88.0f);
	ASSERT_TRUE(Start(scene, eye, 60.0f));
	const ViewTargetId view = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	const ViewDesc desc = Oblique(eye, target);
	ASSERT_TRUE(SettleLayers(view, desc));
	ASSERT_TRUE(SettleDetails(view, desc));
	Vector<u8> before{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(Draw(view, desc, before, size));
	const u32 green = CountGreen(before);
	ASSERT_GT(green, 200u);
	const RHI::BufferHandle pool = Runtime()->GetDetails().GetPool();

	RHI::Device* device = RenderSystem::GetDevice();
	device->SimulateLoss();
	for (u32 frame = 0; frame < 120 && device->IsLost(); ++frame) {
		RenderSystem::SubmitView(view, desc);
		RenderSystem::RenderAll();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
	}
	ASSERT_FALSE(device->IsLost());
	ASSERT_TRUE(SettleLayers(view, desc));
	ASSERT_TRUE(SettleDetails(view, desc));
	Vector<u8> after{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(view, desc, after, size));
	EXPECT_EQ(Runtime()->GetDetails().GetPool(), pool);
	EXPECT_EQ(CountGreen(after), green);
	RenderSystem::DestroyViewTarget(view);
}

TEST_F(TerrainDetailDrawTest, NoKindsMakeNoPool) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Bare");
	const Vec3 eye(100.0f, 6.0f, 88.0f);
	ASSERT_TRUE(Start(scene, eye, 60.0f));
	const ViewTargetId view = RenderSystem::CreateViewTarget({64, 64});
	ASSERT_NE(view, INVALID_VIEW_TARGET);
	const ViewDesc desc = Oblique(eye, Vec3(100.0f, 0.0f, 100.0f));
	ASSERT_TRUE(SettleLayers(view, desc));
	EXPECT_EQ(_terrain->GetDetailInstanceCount(), 0u);
	EXPECT_FALSE(Runtime()->GetDetails().GetPool().IsValid());
	RenderSystem::DestroyViewTarget(view);
}

#endif
