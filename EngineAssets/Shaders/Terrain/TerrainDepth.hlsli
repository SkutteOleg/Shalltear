#ifndef SHALLTEAR_TERRAIN_DEPTH_HLSLI
#define SHALLTEAR_TERRAIN_DEPTH_HLSLI

#include "Terrain/TerrainData.hlsli"

#if defined(SHALLTEAR_DEPTH_NO_COLOR)

void PSMain(TerrainVaryings input) {
}

#elif defined(SHALLTEAR_DEPTH_VALUE)

uint PSMain(TerrainVaryings input) : SV_Target0 {
	return gTerrain.value;
}

#elif defined(SHALLTEAR_DEPTH_PROGRAM)

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	return float4(TerrainPageNormal(input) * 0.5 + 0.5, 1.0);
}

#endif

#endif
