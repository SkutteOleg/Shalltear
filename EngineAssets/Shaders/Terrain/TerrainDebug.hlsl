#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip value

#include "ShalltearCommon.hlsli"
#include "Terrain/TerrainVertex.hlsli"
#include "Terrain/TerrainData.hlsli"
#include "Terrain/TerrainDepth.hlsli"

#define TERRAIN_DEBUG_LEVELS 2u
#define TERRAIN_DEBUG_PAGES 3u
#define TERRAIN_DEBUG_WEIGHTS 4u

TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float3 TerrainDebugHue(float hue) {
	float3 ramp = saturate(abs(frac(hue + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
	return lerp(float3(0.15, 0.15, 0.15), float3(0.9, 0.9, 0.9), ramp);
}

float3 TerrainDebugLevel(uint level) {
	return TerrainDebugHue(float(level) / 8.0);
}

float3 TerrainDebugPage(TerrainPixel pixel) {
	float2 edge = min(pixel.data.cell, TERRAIN_HALF_PAGE * 2.0 - pixel.data.cell);
	float2 perPixel = max(abs(pixel.cellDx) + abs(pixel.cellDy), 1e-4);
	float2 pixels = edge / perPixel;
	float outline = saturate(min(pixels.x, pixels.y) - 0.5);
	float arrival = 0.4 + 0.6 * pixel.data.page.arrival;
	return TerrainDebugLevel(pixel.data.page.flags >> 16u) * arrival * lerp(0.2, 1.0, outline);
}

float3 TerrainDebugWeights(TerrainWeights weights) {
	float3 color = float3(0.0, 0.0, 0.0);
	[unroll] for (uint entry = 0u; entry < TERRAIN_ENTRIES; ++entry) {
		if (weights.slot[entry] != TERRAIN_NO_LAYER) {
			color += weights.weight[entry] * TerrainDebugHue(frac(float(weights.slot[entry]) * 0.618034));
		}
	}
	return color / max(weights.coverage, 1e-4);
}

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	TerrainPixel pixel = TerrainPixelOf(input);
	TerrainWeights weights = TerrainPixelWeights(pixel);
	if (weights.coverage < 0.5) {
		discard;
	}
	uint view = (gTerrain.flags >> TERRAIN_DEBUG_SHIFT) & 0xFu;
	float3 color;
	if (view == TERRAIN_DEBUG_LEVELS) {
		color = TerrainDebugLevel(input.level);
	} else if (view == TERRAIN_DEBUG_PAGES) {
		color = TerrainDebugPage(pixel);
	} else if (view == TERRAIN_DEBUG_WEIGHTS) {
		color = TerrainDebugWeights(weights);
	} else {
		color = TerrainPixelNormal(pixel) * 0.5 + 0.5;
	}
	return float4(color, 1.0);
}

#endif
