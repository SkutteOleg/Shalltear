#pragma once

#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear::TerrainImpl {

	struct TerrainSettings {
		SLT_REFLECT_VALUE(TerrainSettings)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_SETTINGS_CATEGORY("Terrain")
		SLT_REFLECT_FIELD(layerTextureSize, SLT_RANGE(64.0f, 4096.0f), SLT_MUTABILITY(::Shalltear::MutabilityClass::Restart))
		SLT_REFLECT_FIELD(mobileLayerTextureSize, SLT_RANGE(64.0f, 4096.0f), SLT_MUTABILITY(::Shalltear::MutabilityClass::Restart))
		SLT_REFLECT_FIELD(pageBudget, SLT_RANGE(16.0f, 256.0f), SLT_MUTABILITY(::Shalltear::MutabilityClass::Restart))
		SLT_REFLECT_FIELD(readsInFlight, SLT_RANGE(1.0f, 32.0f))
		SLT_REFLECT_FIELD(uploadsPerFrame, SLT_RANGE(1.0f, 32.0f))
		SLT_REFLECT_FIELD(detailInstanceBudget, SLT_RANGE(0.0f, 4000000.0f))
		SLT_END_REFLECT()

		u32 layerTextureSize = 1024;
		u32 mobileLayerTextureSize = 512;
		// at most 256 (WebGPU's array layer limit)
		u32 pageBudget = 128;
		u32 readsInFlight = 4;
		u32 uploadsPerFrame = 2;
		u32 detailInstanceBudget = 400000;
	};

	const TerrainSettings& GetSettings();

} // namespace Shalltear::TerrainImpl
