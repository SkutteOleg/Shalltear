#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageFormat.h"
#include "TerrainToolsAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::TerrainTools {

	// rows 1st, row 0 at the lowest z
	struct HeightImage {
		u32 width = 0;
		u32 height = 0;
		Vector<u16> samples{GetMemoryResource(MemTag::Editor)};
	};

	// rows 1st, row 0 at the lowest z
	struct WeightImage {
		u32 width = 0;
		u32 height = 0;
		u32 channels = 1;
		Vector<u8> values{GetMemoryResource(MemTag::Editor)};
	};

	enum class ByteOrder : u8 {
		Little,
		Big,
	};

	struct RawLayout {
		u32 headerBytes = 0;
		u32 width = 0;
		u32 height = 0;
		// 8 or 16
		u32 bits = 16;
		ByteOrder order = ByteOrder::Little;
		bool flip = false;
	};

	struct HeightRange {
		f32 zeroMeters = 0.0f;
		f32 fullMeters = 0.0f;
	};

	SHALLTEAR_TERRAINTOOLS_API u32 SquareRawSide(u64 fileBytes, u32 headerBytes, u32 bits);
	SHALLTEAR_TERRAINTOOLS_API bool DecodeRawHeights(std::span<const u8> file, const RawLayout& layout, HeightImage& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API void EncodeRawHeights(const HeightImage& image, ByteOrder order, bool flip, Vector<u8>& out);
	SHALLTEAR_TERRAINTOOLS_API bool DecodePNGHeights(std::span<const u8> file, bool flip, HeightImage& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool EncodePNGHeights(const HeightImage& image, bool flip, Vector<u8>& out);
	SHALLTEAR_TERRAINTOOLS_API void ResampleHeights(const HeightImage& in, u32 width, u32 height, HeightImage& out);

	SHALLTEAR_TERRAINTOOLS_API HeightRange TerrainRange(const TerrainImpl::TerrainGrid& grid);
	SHALLTEAR_TERRAINTOOLS_API void MapToTerrain(const HeightImage& file, const HeightRange& range, const TerrainImpl::TerrainGrid& grid, HeightImage& out,
												 u64& outClamped);
	SHALLTEAR_TERRAINTOOLS_API void MapFromTerrain(const HeightImage& terrain, const TerrainImpl::TerrainGrid& grid, const HeightRange& range, HeightImage& out,
												   u64& outClamped);

	// channels 1 or 4
	SHALLTEAR_TERRAINTOOLS_API bool DecodePNGWeights(std::span<const u8> file, u32 channels, bool flip, WeightImage& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool EncodePNGWeights(const WeightImage& image, bool flip, Vector<u8>& out);
	SHALLTEAR_TERRAINTOOLS_API void ResampleWeights(const WeightImage& in, u32 width, u32 height, WeightImage& out);

	// pattern with {x} and {z} once each
	SHALLTEAR_TERRAINTOOLS_API str PatternFileName(std::string_view pattern, i32 x, i32 z);
	SHALLTEAR_TERRAINTOOLS_API bool MatchPatternFileName(std::string_view pattern, std::string_view name, i32& outX, i32& outZ);

} // namespace Shalltear::TerrainTools
