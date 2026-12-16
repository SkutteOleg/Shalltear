#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Layers/LayerPack.h"

#include <cmath>
#include <functional>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;

namespace {

	LayerSource MakeSource(Vec2I size, RHI::Format format, const std::function<Color32(i32 x, i32 y)>& texel) {
		LayerSource source;
		source.present = true;
		source.format = format;
		source.size = size;
		source.mips = 1;
		source.pixels.resize(static_cast<size_t>(size.x) * size.y * 4);
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = 0; x < size.x; ++x) {
				const Color32 value = texel(x, y);
				u8* to = source.pixels.data() + (static_cast<size_t>(y) * size.x + x) * 4;
				to[0] = value.r;
				to[1] = value.g;
				to[2] = value.b;
				to[3] = value.a;
			}
		}
		return source;
	}

	f32 Linear(u8 value) {
		const f32 c = static_cast<f32>(value) / 255.0f;
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}

	const u8* Texel(const LayerPack& pack, LayerKind kind, u32 mip, u32 x, u32 y) {
		const u32 side = std::max(pack.side >> mip, 1u);
		const u64 offset = LayerMipOffset(pack.formats.Of(kind), pack.side, mip);
		return pack.kinds[static_cast<u32>(kind)].data() + offset + (static_cast<size_t>(y) * side + x) * 4;
	}

} // anonymous namespace

TEST(TerrainLayerPackTest, ResamplesToTheSetSize) {
	LayerInputs inputs;
	inputs.kinds[0] = MakeSource({100, 60}, RHI::Format::RGBA8SRGB, [](i32 x, i32 y) {
		return Color32(static_cast<u8>(x * 255 / 99), static_cast<u8>(y * 255 / 59), 0, 255);
	});
	LayerPack pack;
	str error;
	ASSERT_TRUE(BuildLayerPack(inputs, 32, PlainLayerFormats(), pack, error)) << error;
	EXPECT_EQ(pack.side, 32u);
	EXPECT_EQ(pack.mips, 6u);
	for (u32 kind = 0; kind < 3; ++kind) {
		EXPECT_EQ(pack.kinds[kind].size(), LayerMipOffset(RHI::Format::RGBA8Unorm, 32, 6));
	}
	EXPECT_LT(Texel(pack, LayerKind::Color, 0, 0, 0)[0], 6u);
	EXPECT_GT(Texel(pack, LayerKind::Color, 0, 31, 0)[0], 248u);
	EXPECT_LT(Texel(pack, LayerKind::Color, 0, 0, 0)[1], 6u);
	EXPECT_GT(Texel(pack, LayerKind::Color, 0, 0, 31)[1], 248u);
	for (u32 x = 1; x < 32; ++x) {
		EXPECT_GE(Texel(pack, LayerKind::Color, 0, x, 16)[0], Texel(pack, LayerKind::Color, 0, x - 1, 16)[0]);
	}

	LayerInputs larger;
	larger.kinds[0] = MakeSource({64, 64}, RHI::Format::RGBA8SRGB, [](i32 x, i32 y) { return Color32(static_cast<u8>(x * 4), static_cast<u8>(y * 4), 9, 255); });
	LayerPack chain;
	ASSERT_TRUE(BuildLayerPack(larger, 64, PlainLayerFormats(), chain, error)) << error;
	LayerSource withMips = larger.kinds[0];
	withMips.pixels = chain.kinds[0];
	withMips.mips = chain.mips;
	larger.kinds[0] = withMips;
	ASSERT_TRUE(BuildLayerPack(larger, 32, PlainLayerFormats(), pack, error)) << error;
	const u64 skipped = LayerMipOffset(RHI::Format::RGBA8SRGB, 64, 1);
	ASSERT_EQ(pack.kinds[0].size(), chain.kinds[0].size() - skipped);
	EXPECT_TRUE(std::equal(pack.kinds[0].begin(), pack.kinds[0].end(), chain.kinds[0].begin() + static_cast<std::ptrdiff_t>(skipped)));
}

TEST(TerrainLayerPackTest, AverageIsTheSmallestMip) {
	LayerInputs inputs;
	inputs.kinds[0] = MakeSource({64, 64}, RHI::Format::RGBA8SRGB,
								 [](i32 x, i32 y) { return ((x / 8 + y / 8) & 1) != 0 ? Color32(255, 255, 255, 255) : Color32(0, 0, 0, 255); });
	inputs.kinds[2] = MakeSource({64, 64}, RHI::Format::RGBA8Unorm,
								 [](i32 x, i32 y) { return Color32(0, 255, 128, ((x / 4 + y / 4) & 1) != 0 ? 255 : 0); });
	LayerPack pack;
	str error;
	ASSERT_TRUE(BuildLayerPack(inputs, 64, PlainLayerFormats(), pack, error)) << error;
	ASSERT_EQ(pack.mips, 7u);
	EXPECT_NEAR(pack.average.x, 0.5f, 0.01f);
	EXPECT_NEAR(Linear(Texel(pack, LayerKind::Color, 6, 0, 0)[0]), pack.average.x, 0.01f);
	EXPECT_NEAR(Linear(Texel(pack, LayerKind::Color, 4, 2, 1)[0]), pack.average.x, 0.01f);
	EXPECT_NEAR(pack.average.w, 0.5f, 0.01f);
	EXPECT_NEAR(static_cast<f32>(Texel(pack, LayerKind::Mask, 6, 0, 0)[3]) / 255.0f, pack.average.w, 0.01f);
}

TEST(TerrainLayerPackTest, MobileFamilyEncodesASTC) {
	const TextureCodec* codec = TextureCodecs::Find(RHI::Format::ASTC4x4SRGB);
	if (!codec || !codec->encode || !codec->decode) {
		GTEST_SKIP() << "no ASTC codec registered";
	}
	LayerInputs inputs;
	inputs.kinds[0] = MakeSource({16, 16}, RHI::Format::RGBA8SRGB, [](i32, i32) { return Color32(200, 120, 40, 255); });
	LayerPack pack;
	str error;
	ASSERT_TRUE(BuildLayerPack(inputs, 16, MobileLayerFormats(), pack, error)) << error;
	EXPECT_EQ(pack.formats, MobileLayerFormats());
	for (u32 kind = 0; kind < 3; ++kind) {
		EXPECT_EQ(pack.kinds[kind].size(), LayerMipOffset(RHI::Format::ASTC4x4SRGB, 16, pack.mips));
	}
	EXPECT_EQ(pack.kinds[0].size(), 16u * (16 + 4 + 1 + 1 + 1));
	Vector<u8> decoded(16 * 16 * 4, u8{0}, GetMemoryResource(MemTag::Graphics));
	ASSERT_TRUE(codec->decode(RHI::Format::ASTC4x4SRGB, {pack.kinds[0].data(), 16 * 16}, Vec2I(16, 16), decoded));
	EXPECT_NEAR(static_cast<i32>(decoded[0]), 200, 4);
	EXPECT_NEAR(static_cast<i32>(decoded[1]), 120, 4);
	EXPECT_NEAR(static_cast<i32>(decoded[2]), 40, 4);
}

TEST(TerrainLayerPackTest, MissingMaskUsesTheScalars) {
	TextureAsset color;
	color.size = Vec2I(4, 4);
	color.format = RHI::Format::RGBA8SRGB;
	color.storedMipLevels = 1;
	color.pixels.assign(4 * 4 * 4, u8{150});
	TerrainLayer layer;
	layer.color = Handle<TextureAsset>(&color);
	layer.metallic = 0.75f;
	layer.smoothness = 0.25f;
	LayerInputs inputs;
	GatherLayerInputs(layer, inputs);
	EXPECT_TRUE(inputs.kinds[0].present);
	EXPECT_FALSE(inputs.kinds[2].present);
	EXPECT_EQ(inputs.metallic, 0.75f);
	EXPECT_EQ(inputs.smoothness, 0.25f);

	LayerPack pack;
	str error;
	ASSERT_TRUE(BuildLayerPack(inputs, 8, PlainLayerFormats(), pack, error)) << error;
	for (u32 mip = 0; mip < pack.mips; ++mip) {
		const u8* texel = Texel(pack, LayerKind::Mask, mip, 0, 0);
		EXPECT_EQ(texel[0], 255u);
		EXPECT_EQ(texel[1], 255u);
		EXPECT_EQ(texel[2], 128u);
		EXPECT_EQ(texel[3], 255u);
	}
	EXPECT_EQ(pack.average.w, 1.0f);
	const u8* normal = Texel(pack, LayerKind::Normal, 0, 3, 3);
	EXPECT_EQ(normal[0], 128u);
	EXPECT_EQ(normal[1], 128u);
}

TEST(TerrainLayerPackTest, MissingKindsAreMarked) {
	const auto bit = [](LayerKind kind) { return static_cast<u8>(1u << static_cast<u32>(kind)); };
	LayerInputs inputs;
	LayerPack pack;
	str error;
	ASSERT_TRUE(BuildLayerPack(inputs, 8, PlainLayerFormats(), pack, error)) << error;
	EXPECT_EQ(pack.missing, bit(LayerKind::Color) | bit(LayerKind::Normal) | bit(LayerKind::Mask));

	inputs.kinds[1] = MakeSource({8, 8}, RHI::Format::RGBA8Unorm, [](i32, i32) { return Color32(128, 128, 255, 255); });
	ASSERT_TRUE(BuildLayerPack(inputs, 8, PlainLayerFormats(), pack, error)) << error;
	EXPECT_EQ(pack.missing, bit(LayerKind::Color) | bit(LayerKind::Mask));

	inputs.kinds[0] = MakeSource({8, 8}, RHI::Format::RGBA8SRGB, [](i32, i32) { return Color32(90, 80, 70, 255); });
	inputs.kinds[2] = MakeSource({8, 8}, RHI::Format::RGBA8Unorm, [](i32, i32) { return Color32(255, 255, 128, 255); });
	ASSERT_TRUE(BuildLayerPack(inputs, 8, PlainLayerFormats(), pack, error)) << error;
	EXPECT_EQ(pack.missing, 0u);
}

#endif
