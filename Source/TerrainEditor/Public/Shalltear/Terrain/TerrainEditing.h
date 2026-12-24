#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"

#include <span>
#include <string_view>

namespace Shalltear {

	class TerrainAsset;

	namespace TerrainEditing {

		// level 0 samples: position = 1st (x, z), size = count
		SHALLTEAR_TERRAIN_API bool GetHeights(const Handle<TerrainAsset>& terrain, const RectI& samples, Vector<f32>& outMeters);
		SHALLTEAR_TERRAIN_API bool SetHeights(const Handle<TerrainAsset>& terrain, const RectI& samples, std::span<const f32> meters);
		SHALLTEAR_TERRAIN_API bool GetWeights(const Handle<TerrainAsset>& terrain, u32 layer, const RectI& samples, Vector<u8>& outWeights);
		SHALLTEAR_TERRAIN_API bool SetWeights(const Handle<TerrainAsset>& terrain, u32 layer, const RectI& samples, std::span<const u8> weights);
		SHALLTEAR_TERRAIN_API bool GetHoles(const Handle<TerrainAsset>& terrain, const RectI& samples, Vector<u8>& outHoles);
		SHALLTEAR_TERRAIN_API bool SetHoles(const Handle<TerrainAsset>& terrain, const RectI& samples, std::span<const u8> holes);
		SHALLTEAR_TERRAIN_API bool GetDetailDensity(const Handle<TerrainAsset>& terrain, u32 detail, const RectI& samples, Vector<u8>& outDensity);
		SHALLTEAR_TERRAIN_API bool SetDetailDensity(const Handle<TerrainAsset>& terrain, u32 detail, const RectI& samples, std::span<const u8> density);
		SHALLTEAR_TERRAIN_API bool AddTile(const Handle<TerrainAsset>& terrain, i32 x, i32 z);
		SHALLTEAR_TERRAIN_API bool RemoveTile(const Handle<TerrainAsset>& terrain, i32 x, i32 z);
		// calls between BeginEdit and EndEdit are 1 undo step
		SHALLTEAR_TERRAIN_API void BeginEdit(std::string_view label);
		SHALLTEAR_TERRAIN_API void EndEdit();

	} // namespace TerrainEditing

} // namespace Shalltear
