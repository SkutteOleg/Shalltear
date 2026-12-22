#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainRenderFixture.h"

#include "Shalltear/Core/Reflection/Walk.h"

#include <cmath>

using namespace Shalltear;
using namespace TerrainTest;

class TerrainSettingsTest : public TerrainRenderFixture {
protected:
	struct Region {
		f64 fromX = 0.0;
		f64 toX = 0.0;
		f64 fromZ = 0.0;
		f64 toZ = 0.0;
	};

	template <typename T>
	T* Field(const char* name) {
		const FieldInfo* field = FindField(_terrain->GetType(), StringHash(name));
		return field && field->addrFn ? static_cast<T*>(field->addrFn(_terrain.Get())) : nullptr;
	}

	bool Draw(Vector<u8>& pixels) {
		for (u32 frame = 0; frame < 3; ++frame) {
			RenderSystem::SubmitView(_target, _desc);
			RenderSystem::RenderAll();
			_firstDraws = frame == 0 ? RenderSystem::GetStats().drawCalls : _firstDraws;
			TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
		}
		return RenderSystem::ReadbackViewTarget(_target, pixels, _size);
	}

	u32 Patches() {
		TerrainImpl::TerrainRuntime* runtime = Runtime();
		return runtime && runtime->GetSelectionCount() == 1 ? static_cast<u32>(runtime->GetSelection(0).size()) : 0u;
	}

	template <typename Value>
	void Sample(const Vector<u8>& pixels, const Region& region, Value&& value) {
		for (f64 z = region.fromZ; z <= region.toZ; z += 0.5) {
			for (f64 x = region.fromX; x <= region.toX; x += 0.5) {
				const Vec3 point(static_cast<f32>(x), static_cast<f32>(SurfaceHeight(ModelGrid(), Shape::Model, x, z)), static_cast<f32>(z));
				value(ReadAt(pixels, _size, _desc, point));
			}
		}
	}

	f64 Mean(const Vector<u8>& pixels, const Region& region, u32 channel) {
		f64 sum = 0.0;
		u32 count = 0;
		Sample(pixels, region, [&](const Color32& color) {
			const u8 channels[3] = {color.r, color.g, color.b};
			sum += channels[channel];
			++count;
		});
		return sum / count;
	}

	f64 Difference(const Vector<u8>& pixels, const Region& region, u32 first, u32 second) {
		f64 sum = 0.0;
		u32 count = 0;
		Sample(pixels, region, [&](const Color32& color) {
			const u8 channels[3] = {color.r, color.g, color.b};
			sum += static_cast<f64>(channels[first]) - static_cast<f64>(channels[second]);
			++count;
		});
		return sum / count;
	}

	f64 Spread(const Vector<u8>& pixels, const Region& region) {
		f64 sum = 0.0;
		f64 squares = 0.0;
		u32 count = 0;
		Sample(pixels, region, [&](const Color32& color) {
			sum += color.r;
			squares += static_cast<f64>(color.r) * color.r;
			++count;
		});
		const f64 mean = sum / count;
		return std::sqrt(std::max(squares / count - mean * mean, 0.0));
	}

	static f64 Brightness(const Vector<u8>& pixels) {
		f64 sum = 0.0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			sum += static_cast<f64>(pixels[at]) + pixels[at + 1] + pixels[at + 2];
		}
		return sum / static_cast<f64>(pixels.size() / 4);
	}

	static u32 Drawn(const Vector<u8>& pixels) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += pixels[at] + pixels[at + 1] + pixels[at + 2] > 12 ? 1u : 0u;
		}
		return count;
	}

	ViewTargetId _target = INVALID_VIEW_TARGET;
	ViewDesc _desc;
	Vec2I _size{};
	u32 _firstDraws = 0;
};

TEST_F(TerrainSettingsTest, EachPropertyReachesTheDraw) {
	if (!Ready()) {
		GTEST_SKIP() << "no Vulkan device or engine shaders didn't import";
	}
	TerrainLayer* checker = AddLayer(Color32(255, 255, 255, 255), MakeLayerTexture({4, 4}, false, [](i32, i32) { return Color32(0, 255, 255, 0); }));
	checker->color = Handle<TextureAsset>(MakeLayerTexture({8, 8}, true, [](i32 x, i32 y) {
		return (((x / 4) + (y / 4)) & 1) != 0 ? Color32(240, 40, 30, 255) : Color32(90, 15, 10, 255);
	}));
	checker->size = Vec2(4.0f, 4.0f);
	_asset->layers.push_back(Handle<TerrainLayer>());
	_weightCount = 2;
	_weights = [](f64 x, f64, std::span<f64> weights) {
		weights[0] = std::clamp((304.0 - x) / 8.0, 0.0, 1.0);
		weights[1] = 1.0 - weights[0];
		return 1.0;
	};
	Handle<Scene> scene = SceneSystem::CreateScene("Ground");
	Handle<Light> sun = AddSun(scene, Vec3(50.0f, 30.0f, 0.0f), false);
	MakeTerrain(scene, Shape::Model, 1);
	const Vec3 eye(300.0f, static_cast<f32>(ModelHeight(300.0, 200.0) + 3.0), 200.0f);
	ASSERT_TRUE(Settle(eye));
	_target = RenderSystem::CreateViewTarget({512, 512});
	ASSERT_NE(_target, INVALID_VIEW_TARGET);
	_desc = Looking(eye, Vec3(300.0f, static_cast<f32>(ModelHeight(300.0, 240.0)), 240.0f), 60.0f);
	_desc.tonemap = false;
	ASSERT_TRUE(SettleLayers(_target, _desc));
	const Region checks{286.0, 294.0, 226.0, 240.0};
	const Region middle{297.0, 303.0, 222.0, 236.0};
	const Region plain{310.0, 315.0, 230.0, 240.0};
	Vector<u8> base{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(Draw(base));
	const u32 patches = Patches();
	ASSERT_GT(patches, 0u);
	ASSERT_GT(Drawn(base), static_cast<u32>(_size.x * _size.y / 2));

	bool* draw = Field<bool>("_draw");
	ASSERT_NE(draw, nullptr);
	const u32 resident = Runtime()->GetStore().GetCounters().resident;
	*draw = false;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_EQ(Drawn(pixels), 0u);
	EXPECT_LT(Runtime()->GetStore().GetCounters().resident, resident);
	*draw = true;
	ASSERT_TRUE(Settle(eye));
	ASSERT_TRUE(SettleLayers(_target, _desc));

	f32* pixelError = Field<f32>("_pixelError");
	ASSERT_NE(pixelError, nullptr);
	*pixelError = 16.0f;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_LT(Patches(), patches);
	*pixelError = 2.0f;

	f32* fullDistance = Field<f32>("_fullResolutionDistance");
	ASSERT_NE(fullDistance, nullptr);
	*fullDistance = 16.0f;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_LT(Patches(), patches);
	*fullDistance = 256.0f;
	ASSERT_TRUE(Settle(eye));
	ASSERT_TRUE(SettleLayers(_target, _desc));

	f32* layerDistance = Field<f32>("_layerDistance");
	ASSERT_NE(layerDistance, nullptr);
	const f64 nearSpread = Spread(base, checks);
	*layerDistance = 0.0f;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_GT(nearSpread, 20.0);
	EXPECT_LT(Spread(pixels, checks), nearSpread / 3.0);
	*layerDistance = 384.0f;

	f32* heightTransition = Field<f32>("_heightTransition");
	ASSERT_NE(heightTransition, nullptr);
	*heightTransition = 1.0f;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_LT(Mean(pixels, middle, 1), Mean(base, middle, 1) - 10.0);
	*heightTransition = 0.0f;

	ShadowCasting* castShadows = Field<ShadowCasting>("_castShadows");
	ASSERT_NE(castShadows, nullptr);
	sun->SetCastShadows(true);
	ASSERT_TRUE(Draw(pixels));
	const u32 casting = _firstDraws;
	*castShadows = ShadowCasting::Off;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_LT(_firstDraws, casting);
	*castShadows = ShadowCasting::ShadowsOnly;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_EQ(Drawn(pixels), 0u);
	EXPECT_GT(_firstDraws, 0u);
	*castShadows = ShadowCasting::On;
	sun->SetCastShadows(false);

	MaterialAsset* green = LoadMaterial("Green.mat", Guid::FromString("4f3b17fb95792d15-5eeb665ea2aa7deb"),
										"\t\"floats\": { \"smoothness\": 0.1 },\n\t\"colors\": { \"baseColor\": [0.1, 0.8, 0.1, 1] }");
	ASSERT_NE(green, nullptr);
	Handle<MaterialAsset>* material = Field<Handle<MaterialAsset>>("_material");
	ASSERT_NE(material, nullptr);
	*material = Handle<MaterialAsset>(green);
	ASSERT_TRUE(Draw(pixels));
	EXPECT_GT(Difference(pixels, plain, 1, 0), Difference(base, plain, 1, 0) + 30.0);
	green->SetColor("baseColor", Color(0.1f, 0.1f, 0.8f, 1.0f));
	ASSERT_TRUE(Draw(pixels));
	EXPECT_GT(Difference(pixels, plain, 2, 0), Difference(base, plain, 2, 0) + 30.0);
	*material = {};

	u32* layers = Field<u32>("_renderingLayerMask");
	ASSERT_NE(layers, nullptr);
	sun->SetRenderingLayerMask(2u);
	ASSERT_TRUE(Draw(pixels));
	const f64 unlit = Brightness(pixels);
	*layers = 3u;
	ASSERT_TRUE(Draw(pixels));
	EXPECT_GT(Brightness(pixels), unlit + 20.0);
	*layers = 1u;
	sun->SetRenderingLayerMask(~0u);
	RenderSystem::DestroyViewTarget(_target);
}

#endif
