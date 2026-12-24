#include "TestsPCH.h"

#include "Exchange/HeightMaps.h"
#include "Pages/PageFormat.h"

#include <algorithm>
#include <cstring>

using namespace Shalltear;
using namespace Shalltear::TerrainTools;

namespace {

	HeightImage Ramp(u32 width, u32 height) {
		HeightImage image;
		image.width = width;
		image.height = height;
		for (u32 z = 0; z < height; ++z) {
			for (u32 x = 0; x < width; ++x) {
				image.samples.push_back(static_cast<u16>(300 + x * 1000 + z * 7));
			}
		}
		return image;
	}

	HeightImage Slope(u32 width, u32 height) {
		HeightImage image;
		image.width = width;
		image.height = height;
		for (u32 z = 0; z < height; ++z) {
			for (u32 x = 0; x < width; ++x) {
				image.samples.push_back(static_cast<u16>(100 + x * 1000 + z * 3000));
			}
		}
		return image;
	}

	u16 Sample(const HeightImage& image, u32 x, u32 z) {
		return image.samples[static_cast<size_t>(z) * image.width + x];
	}

	u16 Little(const Vector<u8>& bytes, size_t at) {
		return static_cast<u16>(bytes[at] | (bytes[at + 1] << 8));
	}

} // anonymous namespace

TEST(TerrainExchangeTest, RawRoundTripsInBothByteOrders) {
	const HeightImage ramp = Ramp(5, 3);
	for (const ByteOrder order : {ByteOrder::Little, ByteOrder::Big}) {
		for (const bool flip : {false, true}) {
			Vector<u8> body{GetMemoryResource(MemTag::Editor)};
			EncodeRawHeights(ramp, order, flip, body);
			ASSERT_EQ(body.size(), 5u * 3u * 2u);
			Vector<u8> file(3, u8{0xAB}, GetMemoryResource(MemTag::Editor));
			file.insert(file.end(), body.begin(), body.end());
			RawLayout layout;
			layout.headerBytes = 3;
			layout.width = 5;
			layout.height = 3;
			layout.order = order;
			layout.flip = flip;
			HeightImage read;
			str error;
			ASSERT_TRUE(DecodeRawHeights(file, layout, read, error)) << error;
			EXPECT_EQ(read.width, 5u);
			EXPECT_EQ(read.height, 3u);
			EXPECT_EQ(read.samples, ramp.samples) << static_cast<int>(order) << " " << flip;
		}
	}
	Vector<u8> little{GetMemoryResource(MemTag::Editor)};
	EncodeRawHeights(ramp, ByteOrder::Little, false, little);
	EXPECT_EQ(little[0], 300 & 0xFF);
	EXPECT_EQ(little[1], 300 >> 8);
	Vector<u8> big{GetMemoryResource(MemTag::Editor)};
	EncodeRawHeights(ramp, ByteOrder::Big, false, big);
	EXPECT_EQ(big[0], 300 >> 8);
	EXPECT_EQ(big[1], 300 & 0xFF);
	Vector<u8> flipped{GetMemoryResource(MemTag::Editor)};
	EncodeRawHeights(ramp, ByteOrder::Little, true, flipped);
	EXPECT_EQ(Little(flipped, 0), Sample(ramp, 0, 2));

	const u8 narrow[] = {0, 1, 255, 128};
	RawLayout eight;
	eight.width = 2;
	eight.height = 2;
	eight.bits = 8;
	HeightImage wide;
	str error;
	ASSERT_TRUE(DecodeRawHeights(narrow, eight, wide, error)) << error;
	EXPECT_EQ(wide.samples[1], 257u);
	EXPECT_EQ(wide.samples[2], 65535u);
	EXPECT_EQ(wide.samples[3], 128u * 257u);

	RawLayout tooLarge;
	tooLarge.width = 6;
	tooLarge.height = 3;
	EXPECT_FALSE(DecodeRawHeights(little, tooLarge, wide, error));
	EXPECT_FALSE(error.empty());
	EXPECT_EQ(SquareRawSide(3u + 2u * 1025u * 1025u, 3, 16), 1025u);
	EXPECT_EQ(SquareRawSide(1025u * 1025u, 0, 8), 1025u);
	EXPECT_EQ(SquareRawSide(2u * 1025u * 1024u, 0, 16), 0u);
	EXPECT_EQ(SquareRawSide(2u * 1025u * 1025u + 1u, 0, 16), 0u);
}

TEST(TerrainExchangeTest, PNGOfSixteenBitsRoundTrips) {
	const HeightImage ramp = Ramp(7, 4);
	for (const bool flip : {false, true}) {
		Vector<u8> png{GetMemoryResource(MemTag::Editor)};
		ASSERT_TRUE(EncodePNGHeights(ramp, flip, png));
		HeightImage read;
		str error;
		ASSERT_TRUE(DecodePNGHeights(png, flip, read, error)) << error;
		EXPECT_EQ(read.width, 7u);
		EXPECT_EQ(read.height, 4u);
		EXPECT_EQ(read.samples, ramp.samples) << flip;
	}
	Vector<u8> png{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(EncodePNGHeights(ramp, true, png));
	EXPECT_EQ(png[24], 16u);
	EXPECT_EQ(png[25], 0u);
	HeightImage unflipped;
	str error;
	ASSERT_TRUE(DecodePNGHeights(png, false, unflipped, error)) << error;
	EXPECT_EQ(Sample(unflipped, 3, 0), Sample(ramp, 3, 3));
	const u8 text[] = {'n', 'o', 't', ' ', 'a', ' ', 'p', 'n', 'g'};
	EXPECT_FALSE(DecodePNGHeights(text, false, unflipped, error));
	EXPECT_FALSE(error.empty());
}

TEST(TerrainExchangeTest, DifferentSizeIsResampled) {
	const HeightImage plane = Slope(4, 4);
	HeightImage larger;
	ResampleHeights(plane, 7, 7, larger);
	ASSERT_EQ(larger.width, 7u);
	ASSERT_EQ(larger.height, 7u);
	EXPECT_EQ(Sample(larger, 0, 0), Sample(plane, 0, 0));
	EXPECT_EQ(Sample(larger, 6, 0), Sample(plane, 3, 0));
	EXPECT_EQ(Sample(larger, 0, 6), Sample(plane, 0, 3));
	EXPECT_EQ(Sample(larger, 6, 6), Sample(plane, 3, 3));
	for (u32 z = 0; z < 7; z += 2) {
		for (u32 x = 0; x < 7; x += 2) {
			EXPECT_EQ(Sample(larger, x, z), Sample(plane, x / 2, z / 2)) << x << ", " << z;
		}
	}
	EXPECT_EQ(Sample(larger, 3, 3), 100 + 1500 + 4500);
	HeightImage smaller;
	ResampleHeights(plane, 2, 2, smaller);
	EXPECT_EQ(Sample(smaller, 0, 0), Sample(plane, 0, 0));
	EXPECT_EQ(Sample(smaller, 1, 1), Sample(plane, 3, 3));
	HeightImage same;
	ResampleHeights(plane, 4, 4, same);
	EXPECT_EQ(same.samples, plane.samples);
}

TEST(TerrainExchangeTest, ClampedSamplesAreCounted) {
	TerrainImpl::TerrainGrid grid;
	grid.heightBase = -128.0f;
	grid.heightStep = 1.0f / 128.0f;
	HeightImage file;
	file.width = 3;
	file.height = 1;
	file.samples = {0, 32768, 65535};
	HeightImage mapped;
	u64 clamped = 0;
	MapToTerrain(file, HeightRange{-200.0f, 400.0f}, grid, mapped, clamped);
	EXPECT_EQ(clamped, 2u);
	EXPECT_EQ(mapped.samples[0], 0u);
	EXPECT_EQ(mapped.samples[2], 65535u);
	const f64 middle = -200.0 + 32768.0 / 65535.0 * 600.0;
	EXPECT_EQ(mapped.samples[1], static_cast<u16>(std::round((middle + 128.0) * 128.0)));

	MapToTerrain(file, TerrainRange(grid), grid, mapped, clamped);
	EXPECT_EQ(clamped, 0u);
	EXPECT_EQ(mapped.samples, file.samples);
	HeightImage back;
	MapFromTerrain(mapped, grid, TerrainRange(grid), back, clamped);
	EXPECT_EQ(clamped, 0u);
	EXPECT_EQ(back.samples, file.samples);
	MapFromTerrain(mapped, grid, HeightRange{0.0f, 200.0f}, back, clamped);
	EXPECT_EQ(clamped, 2u);
	EXPECT_EQ(back.samples[0], 0u);
	EXPECT_EQ(back.samples[2], 65535u);
}

TEST(TerrainExchangeTest, TiledFolderMapsByItsPattern) {
	EXPECT_EQ(PatternFileName("x{x}_z{z}", -3, 12), "x-3_z12");
	EXPECT_EQ(PatternFileName("tile_{z}_{x}", 5, -1), "tile_-1_5");
	i32 x = 0;
	i32 z = 0;
	EXPECT_TRUE(MatchPatternFileName("x{x}_z{z}", "x-3_z12", x, z));
	EXPECT_EQ(x, -3);
	EXPECT_EQ(z, 12);
	EXPECT_TRUE(MatchPatternFileName("tile_{z}_{x}", "TILE_4_-1", x, z));
	EXPECT_EQ(x, -1);
	EXPECT_EQ(z, 4);
	EXPECT_FALSE(MatchPatternFileName("x{x}_z{z}", "x3_y4", x, z));
	EXPECT_FALSE(MatchPatternFileName("x{x}_z{z}", "x_z4", x, z));
	EXPECT_FALSE(MatchPatternFileName("x{x}_z{z}", "x3_z4b", x, z));
	EXPECT_FALSE(MatchPatternFileName("x{x}", "x3", x, z));
}

TEST(TerrainExchangeTest, FourLayersInOneImage) {
	WeightImage image;
	image.width = 3;
	image.height = 2;
	image.channels = 4;
	for (u32 at = 0; at < 3 * 2; ++at) {
		const u8 first = static_cast<u8>(at * 40);
		image.values.push_back(first);
		image.values.push_back(static_cast<u8>(255 - first));
		image.values.push_back(static_cast<u8>(at));
		image.values.push_back(static_cast<u8>(at * 3));
	}
	for (const bool flip : {false, true}) {
		Vector<u8> png{GetMemoryResource(MemTag::Editor)};
		ASSERT_TRUE(EncodePNGWeights(image, flip, png));
		EXPECT_EQ(png[25], 6u);
		WeightImage read;
		str error;
		ASSERT_TRUE(DecodePNGWeights(png, 4, flip, read, error)) << error;
		EXPECT_EQ(read.channels, 4u);
		EXPECT_EQ(read.width, 3u);
		EXPECT_EQ(read.values, image.values) << flip;
		EXPECT_FALSE(DecodePNGWeights(png, 3, flip, read, error));
	}
	WeightImage gray;
	gray.width = 2;
	gray.height = 1;
	gray.values = {10, 250};
	Vector<u8> png{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(EncodePNGWeights(gray, false, png));
	EXPECT_EQ(png[25], 0u);
	WeightImage read;
	str error;
	ASSERT_TRUE(DecodePNGWeights(png, 1, false, read, error)) << error;
	EXPECT_EQ(read.values, gray.values);
	WeightImage wider;
	ResampleWeights(image, 5, 3, wider);
	EXPECT_EQ(wider.channels, 4u);
	ASSERT_EQ(wider.values.size(), 5u * 3u * 4u);
	EXPECT_TRUE(std::equal(image.values.begin(), image.values.begin() + 4, wider.values.begin()));
}
