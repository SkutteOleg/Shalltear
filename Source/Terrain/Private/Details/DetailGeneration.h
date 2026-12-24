#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Details/DetailFormat.h"
#include "Pages/PageFormat.h"

#include <span>

namespace Shalltear::TerrainImpl {

	struct DetailRule {
		f32 density = 4.0f;
		f32 minWidth = 0.5f;
		f32 maxWidth = 1.0f;
		f32 minHeight = 0.5f;
		f32 maxHeight = 1.0f;
		f32 noiseSpread = 8.0f;
		u32 seed = 0;
		u32 kind = 0;
	};

	// page-local level 0 samples, surface may be empty
	struct DetailInputs {
		PageKey page;
		std::span<const u16> heights;
		std::span<const u8> surface;
		std::span<const u8> density;
	};

	// sorted by threshold, padded with empty places to whole chunks
	void GenerateDetailPatch(const DetailInputs& inputs, const TerrainGrid& grid, u32 patchX, u32 patchZ, const DetailRule& rule,
							 Vector<GPUDetailInstance>& out);

	u32 CountDetailInstances(std::span<const GPUDetailInstance> instances);

	f32 DetailThresholdOf(const GPUDetailInstance& instance);

} // namespace Shalltear::TerrainImpl
