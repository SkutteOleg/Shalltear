#ifndef SHALLTEAR_TERRAIN_DATA_HLSLI
#define SHALLTEAR_TERRAIN_DATA_HLSLI

#include "Terrain/TerrainVertex.hlsli"

#define TERRAIN_PAGE_TEXELS 272.0
#define TERRAIN_PAGE_BORDER 7.0
#define TERRAIN_HALF_PAGE 128.0
#define TERRAIN_NO_DATA 0xFFFFFFFFu

[[vk::binding(1, 1)]] Texture2DArray<float4> pageNormals;
[[vk::binding(2, 1)]] SamplerState pageNormalsSampler;
[[vk::binding(3, 1)]] Texture2DArray<float4> pageWeights;
[[vk::binding(4, 1)]] SamplerState pageWeightsSampler;
[[vk::binding(5, 1)]] Texture2DArray<float4> pageWide;
[[vk::binding(6, 1)]] SamplerState pageWideSampler;

struct TerrainDataLevel {
	TerrainPage page;
	uint slot;
	float2 cell;
	// cell gradient scale relative to drawn page
	float scale;
	float fade;
};

float2 TerrainPlaceInParent(TerrainPage page) {
	return float2(float(page.flags & 1u), float((page.flags >> 1u) & 1u)) * TERRAIN_HALF_PAGE;
}

// level from distance (pages drawn past their parent's ring)
TerrainDataLevel TerrainFindDataLevel(uint slot, float2 cell, float3 positionRWS) {
	TerrainDataLevel data;
	data.slot = slot;
	data.page = TerrainLoadPage(slot);
	data.cell = cell;
	data.scale = 1.0;
	uint level = data.page.flags >> 16u;
	float distance = length(positionRWS - gTerrain.viewpointRWS);
	float wanted = floor(log2(max(distance / gTerrain.fullDistance, 1e-6))) + 1.0;
	[loop] for (uint step = 0u; step < 8u && float(level) < wanted && data.page.parent != data.slot; ++step) {
		data.cell = TerrainPlaceInParent(data.page) + data.cell * 0.5;
		data.scale *= 0.5;
		data.slot = data.page.parent;
		data.page = TerrainLoadPage(data.slot);
		level += 1u;
	}
	float ring = saturate((distance / (gTerrain.fullDistance * exp2(float(level))) - 0.75) * 4.0);
	data.fade = data.page.parent != data.slot ? max(ring, 1.0 - data.page.arrival) : 0.0;
	return data;
}

float3 TerrainDataPlace(TerrainPage page, float2 cell) {
	float2 dataCell = float2(page.dataOffsetX, page.dataOffsetZ) + cell * page.dataScale;
	return float3((dataCell + TERRAIN_PAGE_BORDER + 0.5) / TERRAIN_PAGE_TEXELS, float(page.dataSlice));
}

float2 TerrainNormalXZ(TerrainPage page, float2 cell, float2 cellDx, float2 cellDy) {
	if (page.dataSlice == TERRAIN_NO_DATA) {
		return float2(0.0, 0.0);
	}
	float scale = page.dataScale / TERRAIN_PAGE_TEXELS;
	float4 texel = pageNormals.SampleGrad(pageNormalsSampler, TerrainDataPlace(page, cell), cellDx * scale, cellDy * scale);
	return texel.xy * 2.0 - 1.0;
}

float3 TerrainPageNormal(TerrainVaryings input) {
	float2 cellDx = ddx(input.pageCell);
	float2 cellDy = ddy(input.pageCell);
	TerrainDataLevel data = TerrainFindDataLevel(input.page, input.pageCell, input.positionRWS);
	float2 normal = TerrainNormalXZ(data.page, data.cell, cellDx * data.scale, cellDy * data.scale);
	if (data.fade > 0.0) {
		float2 parentCell = TerrainPlaceInParent(data.page) + data.cell * 0.5;
		float parentScale = data.scale * 0.5;
		normal = lerp(normal, TerrainNormalXZ(TerrainLoadPage(data.page.parent), parentCell, cellDx * parentScale, cellDy * parentScale), data.fade);
	}
	return float3(normal.x, sqrt(saturate(1.0 - dot(normal, normal))), normal.y);
}

#endif
