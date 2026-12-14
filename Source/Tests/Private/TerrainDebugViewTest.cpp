#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"
#include "TerrainShaders.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Reflection/Walk.h"
#include "Shalltear/Editor/CookOps.h"

#include <cmath>
#include <set>

using namespace Shalltear;
using namespace TerrainTest;

class TerrainDebugViewTest : public TerrainRenderFixture {
protected:
	using View = TerrainImpl::TerrainDebugView;

	void SetUp() override {
		TerrainRenderFixture::SetUp();
		AddLayer(Color32(200, 60, 40, 255));
		AddLayer(Color32(40, 60, 200, 255));
		_weightCount = 2;
		_weights = [](f64 x, f64, std::span<f64> weights) {
			weights[x < 250.0 ? 0 : 1] = 1.0;
			return 1.0;
		};
	}

	bool RenderView(ViewTargetId target, const ViewDesc& desc, View view, Vector<u8>& pixels, Vec2I& size) {
		TerrainImpl::TerrainAccess::SetDebugView(*_terrain, view);
		for (u32 frame = 0; frame < 3; ++frame) {
			RenderSystem::SubmitView(target, desc);
			RenderSystem::RenderAll();
		}
		return RenderSystem::ReadbackViewTarget(target, pixels, size);
	}

	static u8 Encode(f32 linear) {
		const f32 encoded = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
		return static_cast<u8>(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f));
	}

	static Color32 Hue(f32 hue, f32 scale = 1.0f) {
		const f32 offsets[3] = {0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
		u8 channels[3] = {};
		for (u32 channel = 0; channel < 3; ++channel) {
			const f32 place = hue + offsets[channel] - std::floor(hue + offsets[channel]);
			const f32 ramp = std::clamp(std::abs(place * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
			channels[channel] = Encode((0.15f + 0.75f * ramp) * scale);
		}
		return Color32(channels[0], channels[1], channels[2], 255);
	}

	static i32 Distance(const Color32& a, const Color32& b) {
		return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
	}

	static bool IsClear(const Color32& color) { return color.r + color.g + color.b < 12; }

	static i32 LevelOf(const Color32& color) {
		for (u32 level = 0; level < 8; ++level) {
			if (Distance(color, Hue(static_cast<f32>(level) / 8.0f)) < 24) {
				return static_cast<i32>(level);
			}
		}
		return -1;
	}

	static i32 SlotOf(const Color32& color) {
		for (u32 slot = 0; slot < 64; ++slot) {
			const f32 hue = static_cast<f32>(slot) * 0.618034f;
			if (Distance(color, Hue(hue - std::floor(hue))) < 24) {
				return static_cast<i32>(slot);
			}
		}
		return -1;
	}
};

TEST_F(TerrainDebugViewTest, EachViewDraws) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(250.0f, static_cast<f32>(ModelHeight(250.0, 100.0) + 12.0), 100.0f);
	ASSERT_TRUE(Settle(eye));
	const ViewTargetId target = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(target, INVALID_VIEW_TARGET);
	ViewDesc along = Looking(eye, eye + Vec3(0.0f, -0.2f, 1.0f), 60.0f);
	along.tonemap = false;
	ViewDesc down = LookingDown(Vec3(256.0f, eye.y + 40.0f, 120.0f), 32.0f);
	down.tonemap = false;
	ASSERT_TRUE(SettleLayers(target, along));

	Vector<u8> lit{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderView(target, along, View::None, lit, size));

	ASSERT_TRUE(RenderView(target, along, View::Levels, pixels, size));
	u32 terrain = 0;
	u32 matched = 0;
	std::set<i32> levels;
	i32 nearLevel = 8;
	i32 farLevel = -1;
	for (i32 y = 0; y < size.y; ++y) {
		for (i32 x = 0; x < size.x; ++x) {
			const Color32 color = Read(pixels, size, x, y);
			if (IsClear(color)) {
				continue;
			}
			++terrain;
			const i32 level = LevelOf(color);
			matched += level >= 0 ? 1u : 0u;
			if (level >= 0) {
				levels.insert(level);
				nearLevel = y == size.y - 1 ? std::min(nearLevel, level) : nearLevel;
				farLevel = std::max(farLevel, level);
			}
		}
	}
	EXPECT_GT(terrain, static_cast<u32>(size.x * size.y / 2));
	EXPECT_GE(matched * 100, terrain * 98) << matched << " of " << terrain << " pixels have a level's color";
	EXPECT_GE(levels.size(), 2u);
	EXPECT_LT(nearLevel, farLevel);

	Vector<u8> wire{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderView(target, along, View::Wireframe, wire, size));
	u32 lines = 0;
	u32 same = 0;
	for (size_t at = 0; at + 3 < wire.size(); at += 4) {
		const Color32 before(lit[at], lit[at + 1], lit[at + 2], 255);
		const Color32 after(wire[at], wire[at + 1], wire[at + 2], 255);
		lines += Distance(after, Color32(63, 63, 63, 255)) < 12 && Distance(before, after) > 24 ? 1u : 0u;
		same += Distance(before, after) < 6 ? 1u : 0u;
	}
	if (RenderSystem::GetDevice()->SupportsFillMode(RHI::FillMode::Wireframe)) {
		EXPECT_GT(lines, static_cast<u32>(size.x * size.y / 20));
		EXPECT_GT(same, static_cast<u32>(size.x * size.y / 10));
	} else {
		EXPECT_EQ(same, static_cast<u32>(size.x * size.y));
	}

	ASSERT_TRUE(RenderView(target, down, View::Pages, pixels, size));
	const Vec2 boundary = PixelOf(down, size, Vec3(256.0f, 0.0f, 120.0f));
	const i32 row = static_cast<i32>(std::lround(boundary.y));
	const i32 column = static_cast<i32>(std::lround(boundary.x));
	i32 darkest = 255;
	for (i32 x = column - 2; x <= column + 2; ++x) {
		darkest = std::min<i32>(darkest, Read(pixels, size, x, row).r);
	}
	EXPECT_LT(Distance(Read(pixels, size, column + 16, row), Hue(0.0f)), 24);
	EXPECT_LT(Distance(Read(pixels, size, column - 16, row), Hue(0.0f)), 24);
	EXPECT_LT(darkest, Hue(0.0f).r - 60);

	ASSERT_TRUE(RenderView(target, down, View::Weights, pixels, size));
	const i32 first = SlotOf(ReadAt(pixels, size, down, Vec3(244.0f, 0.0f, 120.0f)));
	const i32 second = SlotOf(ReadAt(pixels, size, down, Vec3(266.0f, 0.0f, 120.0f)));
	EXPECT_GE(first, 0);
	EXPECT_GE(second, 0);
	EXPECT_NE(first, second);

	ASSERT_TRUE(RenderView(target, down, View::Normals, pixels, size));
	u32 upward = 0;
	for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
		upward += pixels[at + 1] > 200 && pixels[at + 1] >= pixels[at] && pixels[at + 1] >= pixels[at + 2] ? 1u : 0u;
	}
	EXPECT_GT(upward * 10, static_cast<u32>(size.x * size.y * 9));
	RenderSystem::DestroyViewTarget(target);
}

TEST_F(TerrainDebugViewTest, ABuildHasNoDebugShader) {
	if (!TestPlatform::CompilesShaders()) {
		GTEST_SKIP() << "no shader compiler on this platform";
	}
	EXPECT_EQ(FindField(Terrain::GetReflectType(), StringHash("_debugView")), nullptr);
	Vector<Guid> roots{GetMemoryResource(MemTag::Editor)};
	roots.push_back(TerrainImpl::TerrainMaterial);
	CookOps::CookClosure closure;
	str error;
	ASSERT_TRUE(CookOps::ComputeClosure(roots, closure, error)) << error;
	const Guid debugMaterial = TerrainImpl::DebugMaterial;
	const Guid wireMaterial = TerrainImpl::WireMaterial;
	const Guid debugShader = Guid::FromString("b2e04c7a91d35f68-6c1f8a3e27d9b405");
	const Guid wireShader = Guid::FromString("3a9d61f4c08e2b57-e47b20c95a3f6d18");
	const Guid terrainShader = Guid::FromString("4f3b17fb95792d15-5eeb665ea2aa7deb");
	const auto has = [&](const Guid& guid) { return std::find(closure.assets.begin(), closure.assets.end(), guid) != closure.assets.end(); };
	EXPECT_TRUE(has(terrainShader));
	EXPECT_FALSE(has(debugMaterial));
	EXPECT_FALSE(has(wireMaterial));
	EXPECT_FALSE(has(debugShader));
	EXPECT_FALSE(has(wireShader));
}

#endif
