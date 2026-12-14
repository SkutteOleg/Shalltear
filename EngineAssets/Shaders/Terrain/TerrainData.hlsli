#ifndef SHALLTEAR_TERRAIN_DATA_HLSLI
#define SHALLTEAR_TERRAIN_DATA_HLSLI

#include "Terrain/TerrainVertex.hlsli"

#define TERRAIN_PAGE_TEXELS 272.0
#define TERRAIN_PAGE_BORDER 7.0
#define TERRAIN_HALF_PAGE 128.0
#define TERRAIN_NO_DATA 0xFFFFFFFFu
#define TERRAIN_NO_LAYER 255u
#define TERRAIN_ENTRIES 16u

[[vk::binding(1, 1)]] Texture2DArray<float4> pageNormals;
[[vk::binding(2, 1)]] SamplerState pageNormalsSampler;
[[vk::binding(3, 1)]] Texture2DArray<float4> pageWeights;
[[vk::binding(4, 1)]] SamplerState pageWeightsSampler;
[[vk::binding(5, 1)]] Texture2DArray<float4> pageWide;
[[vk::binding(6, 1)]] SamplerState pageWideSampler;
[[vk::binding(7, 1)]] Texture2DArray<float4> layerColors;
[[vk::binding(8, 1)]] SamplerState layerColorsSampler;
[[vk::binding(9, 1)]] Texture2DArray<float4> layerNormals;
[[vk::binding(10, 1)]] SamplerState layerNormalsSampler;
[[vk::binding(11, 1)]] Texture2DArray<float4> layerMasks;
[[vk::binding(12, 1)]] SamplerState layerMasksSampler;

struct TerrainDataLevel {
	TerrainPage page;
	uint slot;
	float2 cell;
	// cell gradient scale relative to drawn page
	float scale;
	float fade;
};

// gradients in data page cells
struct TerrainPixel {
	TerrainDataLevel data;
	float2 cellDx;
	float2 cellDy;
};

// page's 8 entries, then parent's entries absent from page
struct TerrainWeights {
	float weight[TERRAIN_ENTRIES];
	uint slot[TERRAIN_ENTRIES];
	float coverage;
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

TerrainPixel TerrainPixelOf(TerrainVaryings input) {
	float2 cellDx = ddx(input.pageCell);
	float2 cellDy = ddy(input.pageCell);
	TerrainPixel pixel;
	pixel.data = TerrainFindDataLevel(input.page, input.pageCell, input.positionRWS);
	pixel.cellDx = cellDx * pixel.data.scale;
	pixel.cellDy = cellDy * pixel.data.scale;
	return pixel;
}

float3 TerrainDataPlace(TerrainPage page, float2 cell) {
	float2 dataCell = float2(page.dataOffsetX, page.dataOffsetZ) + cell * page.dataScale;
	return float3((dataCell + TERRAIN_PAGE_BORDER + 0.5) / TERRAIN_PAGE_TEXELS, float(page.dataSlice));
}

float4 TerrainSampleData(Texture2DArray<float4> pages, SamplerState pageSampler, TerrainPage page, float2 cell, float2 cellDx, float2 cellDy) {
	float scale = page.dataScale / TERRAIN_PAGE_TEXELS;
	return pages.SampleGrad(pageSampler, TerrainDataPlace(page, cell), cellDx * scale, cellDy * scale);
}

float2 TerrainNormalXZ(TerrainPage page, float2 cell, float2 cellDx, float2 cellDy) {
	if (page.dataSlice == TERRAIN_NO_DATA) {
		return float2(0.0, 0.0);
	}
	return TerrainSampleData(pageNormals, pageNormalsSampler, page, cell, cellDx, cellDy).xy * 2.0 - 1.0;
}

float3 TerrainPixelNormal(TerrainPixel pixel) {
	float2 normal = TerrainNormalXZ(pixel.data.page, pixel.data.cell, pixel.cellDx, pixel.cellDy);
	if (pixel.data.fade > 0.0) {
		float2 parentCell = TerrainPlaceInParent(pixel.data.page) + pixel.data.cell * 0.5;
		float2 parent = TerrainNormalXZ(TerrainLoadPage(pixel.data.page.parent), parentCell, pixel.cellDx * 0.5, pixel.cellDy * 0.5);
		normal = lerp(normal, parent, pixel.data.fade);
	}
	return float3(normal.x, sqrt(saturate(1.0 - dot(normal, normal))), normal.y);
}

float3 TerrainPageNormal(TerrainVaryings input) {
	return TerrainPixelNormal(TerrainPixelOf(input));
}

uint TerrainPaletteSlot(TerrainPage page, uint entry) {
	return ((entry < 4u ? page.palette : page.widePalette) >> ((entry & 3u) * 8u)) & 0xFFu;
}

void TerrainRecordWeights(TerrainPage page, float2 cell, float2 cellDx, float2 cellDy, out float4 first, out float4 second) {
	first = float4(1.0, 0.0, 0.0, 0.0);
	second = float4(0.0, 0.0, 0.0, 0.0);
	if (page.dataSlice != TERRAIN_NO_DATA) {
		first = TerrainSampleData(pageWeights, pageWeightsSampler, page, cell, cellDx, cellDy);
		if ((page.flags & TERRAIN_PAGE_WIDE) != 0u) {
			second = TerrainSampleData(pageWide, pageWideSampler, page, cell, cellDx, cellDy);
		}
	}
}

TerrainWeights TerrainPixelWeights(TerrainPixel pixel) {
	TerrainWeights weights;
	float4 first;
	float4 second;
	TerrainRecordWeights(pixel.data.page, pixel.data.cell, pixel.cellDx, pixel.cellDy, first, second);
	float keep = 1.0 - pixel.data.fade;
	[unroll] for (uint entry = 0u; entry < 4u; ++entry) {
		weights.weight[entry] = first[entry] * keep;
		weights.weight[entry + 4u] = second[entry] * keep;
		weights.weight[entry + 8u] = 0.0;
		weights.weight[entry + 12u] = 0.0;
		weights.slot[entry] = TerrainPaletteSlot(pixel.data.page, entry);
		weights.slot[entry + 4u] = TerrainPaletteSlot(pixel.data.page, entry + 4u);
		weights.slot[entry + 8u] = TERRAIN_NO_LAYER;
		weights.slot[entry + 12u] = TERRAIN_NO_LAYER;
	}
	if (pixel.data.fade > 0.0) {
		TerrainPage parent = TerrainLoadPage(pixel.data.page.parent);
		float2 parentCell = TerrainPlaceInParent(pixel.data.page) + pixel.data.cell * 0.5;
		TerrainRecordWeights(parent, parentCell, pixel.cellDx * 0.5, pixel.cellDy * 0.5, first, second);
		[unroll] for (uint entry = 0u; entry < 8u; ++entry) {
			uint slot = TerrainPaletteSlot(parent, entry);
			// target picked inline: inout arrays overflowed Tint's stack at -Od (gah)
			uint target = entry + 8u;
			[unroll] for (uint own = 8u; own-- > 0u;) {
				target = weights.slot[own] == slot ? own : target;
			}
			float4 record = entry < 4u ? first : second;
			weights.weight[target] += record[entry & 3u] * pixel.data.fade;
			weights.slot[target] = slot;
		}
	}
	weights.coverage = 0.0;
	[unroll] for (uint entry = 0u; entry < TERRAIN_ENTRIES; ++entry) {
		weights.coverage += weights.weight[entry];
	}
	return weights;
}

bool TerrainPixelHasHoles(TerrainPixel pixel) {
	uint flags = pixel.data.page.flags;
	if (pixel.data.fade > 0.0) {
		flags |= TerrainLoadPage(pixel.data.page.parent).flags;
	}
	return (flags & TERRAIN_PAGE_HOLES) != 0u;
}

// a color stage should discard below 0.5 coverage too
void TerrainClipHoles(TerrainPixel pixel) {
#if !defined(TERRAIN_NO_HOLES)
	if (TerrainPixelHasHoles(pixel) && TerrainPixelWeights(pixel).coverage < 0.5) {
		discard;
	}
#endif
}

#endif
