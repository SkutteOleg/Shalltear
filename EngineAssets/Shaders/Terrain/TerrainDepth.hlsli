#ifndef SHALLTEAR_TERRAIN_DEPTH_HLSLI
#define SHALLTEAR_TERRAIN_DEPTH_HLSLI

#include "Terrain/TerrainVertex.hlsli"

float3 TerrainFlatNormal(float3 positionRWS) {
	float3 normal = normalize(cross(ddx(positionRWS), ddy(positionRWS)));
	return normal.y < 0.0 ? -normal : normal;
}

#if defined(SHALLTEAR_DEPTH_NO_COLOR)

void PSMain(TerrainVaryings input) {
}

#elif defined(SHALLTEAR_DEPTH_VALUE)

uint PSMain(TerrainVaryings input) : SV_Target0 {
	return gTerrain.value;
}

#elif defined(SHALLTEAR_DEPTH_PROGRAM)

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	return float4(TerrainFlatNormal(input.positionRWS) * 0.5 + 0.5, 1.0);
}

#endif

#endif
