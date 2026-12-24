#ifndef SHALLTEAR_TERRAIN_VERTEX_HLSLI
#define SHALLTEAR_TERRAIN_VERTEX_HLSLI

// records must match Source/Terrain/Private/Draw/TerrainGPU.h

#include "ShalltearAddress.hlsli"
#include "ShalltearCommon.hlsli"

#define TERRAIN_PATCH_CELLS 32u
#define TERRAIN_GRID_SIDE (TERRAIN_PATCH_CELLS + 3u)
#define TERRAIN_PAGE_SAMPLES 257u
#define TERRAIN_FLAG_ORTHOGRAPHIC 1u
#define TERRAIN_DEBUG_SHIFT 4u
#define TERRAIN_PAGE_WIDE 4u
#define TERRAIN_PAGE_HOLES 8u
#define TERRAIN_NO_ERROR 0xFFFFu

struct TerrainPush {
	ShalltearAddress patches;
	ShalltearAddress pages;
	ShalltearAddress layers;
	float spacing;
	float heightStep;
	float3 viewpointRWS;
	float heightBase;
	float fullDistance;
	// pixels per meter at 1 m over the pixel error
	float errorScale;
	float layerDistance;
	float heightTransition;
	uint value;
	uint drawLayers;
	uint flags;
	// pixels per meter at 1 m
	float cellScale;
};

SHALLTEAR_PUSH_BLOCK(TerrainPush, gTerrain)

struct TerrainPatch {
	float3 originRWS;
	uint page;
	// packed x:12, z:12, level:8 bits, low to high
	uint cell;
	float skirt;
	// 2 errors a word, height steps, parent 1st, low half 1st
	uint errors0;
	uint errors1;
	uint errors2;
	uint errors3;
};

struct TerrainPage {
	ShalltearAddress heights;
	uint parent;
	// level in high half, quadrant in bits 0 (x) and 1 (z)
	uint flags;
	uint dataSlice;
	float dataScale;
	float dataOffsetX;
	float dataOffsetZ;
	float arrival;
	uint palette;
	uint widePalette;
	uint reserved;
};

struct TerrainLayer {
	// repeats per meter in x/z, then their phases at camera
	float4 tiling;
	// rgb, then normal scale
	float4 tint;
	// linear color, then mask smoothness
	float4 average;
	// metallic, smoothness, height bias, flags
	float4 surface;
	// y phase at camera
	float4 vertical;
};

TerrainPatch TerrainLoadPatch(uint instance) {
	return SHALLTEAR_LOAD(TerrainPatch, ShalltearAddressAdd(gTerrain.patches, instance * 40u), 4);
}

TerrainPage TerrainLoadPage(uint page) {
	return SHALLTEAR_LOAD(TerrainPage, ShalltearAddressAdd(gTerrain.pages, page * 48u), 8);
}

// 2 samples a word, low half 1st
float TerrainLoadHeight(ShalltearAddress heights, uint x, uint z) {
	uint index = z * TERRAIN_PAGE_SAMPLES + x;
	uint word = SHALLTEAR_LOAD(uint, ShalltearAddressAdd(heights, (index >> 1u) << 2u), 4);
	uint sample = (word >> ((index & 1u) * 16u)) & 0xFFFFu;
	return gTerrain.heightBase + float(sample) * gTerrain.heightStep;
}

uint TerrainPatchError(TerrainPatch patch, uint step) {
	uint word = step < 4u ? (step < 2u ? patch.errors0 : patch.errors1) : (step < 6u ? patch.errors2 : patch.errors3);
	return (word >> ((step & 1u) * 16u)) & 0xFFFFu;
}

float TerrainSlide(uint error, uint level, float3 positionRWS) {
	float distance = max(length(positionRWS - gTerrain.viewpointRWS), 1e-3);
	float reach = (gTerrain.flags & TERRAIN_FLAG_ORTHOGRAPHIC) != 0u ? 1.0 : distance;
	float size = exp2(float(level));
	float ratio = min(float(error) * gTerrain.heightStep * gTerrain.errorScale, gTerrain.spacing * size * gTerrain.cellScale) / reach;
	float collapse = saturate(3.0 - 2.0 * ratio);
	float edge = saturate((distance / (gTerrain.fullDistance * size) - 0.75) * 4.0);
	return max(collapse, edge);
}

float3 TerrainSamplePosition(TerrainPatch patch, TerrainPage page, uint2 corner, float pageCell, uint2 sample) {
	float height = TerrainLoadHeight(page.heights, sample.x, sample.y);
	float2 offset = (float2(sample) - float2(corner)) * pageCell;
	return patch.originRWS + float3(offset.x, height, offset.y);
}

struct TerrainVaryings {
	float4 positionCS : SV_Position;
	float3 positionRWS : TEXCOORD0;
	float2 pageCell : TEXCOORD1;
	nointerpolation uint page : TEXCOORD2;
	nointerpolation uint level : TEXCOORD3;
};

TerrainVaryings TerrainVertex(uint vertexId, uint instance) {
	TerrainPatch patch = TerrainLoadPatch(instance);
	TerrainPage page = TerrainLoadPage(patch.page);
	uint pageLevel = page.flags >> 16u;
	uint level = patch.cell >> 24u;
	uint stride = 1u << (level - pageLevel);

	int gridX = int(vertexId % TERRAIN_GRID_SIDE) - 1;
	int gridZ = int(vertexId / TERRAIN_GRID_SIDE) - 1;
	bool skirt = gridX < 0 || gridZ < 0 || gridX > int(TERRAIN_PATCH_CELLS) || gridZ > int(TERRAIN_PATCH_CELLS);
	uint cellX = uint(clamp(gridX, 0, int(TERRAIN_PATCH_CELLS)));
	uint cellZ = uint(clamp(gridZ, 0, int(TERRAIN_PATCH_CELLS)));

	uint2 corner = uint2(patch.cell & 0xFFFu, (patch.cell >> 12u) & 0xFFFu);
	float pageCell = gTerrain.spacing * float(1u << pageLevel);
	uint2 at = corner / stride + uint2(cellX, cellZ);
	float3 vertex = TerrainSamplePosition(patch, page, corner, pageCell, at * stride);
	float3 position = vertex;
	float2 sample = float2(at * stride);
	float weight = 1.0;
	uint steps = 8u - (level - pageLevel);
	for (uint k = 0u; k < steps; ++k) {
		uint error = TerrainPatchError(patch, k);
		if (error == TERRAIN_NO_ERROR) {
			break;
		}
		uint2 next = at & ~(1u << k);
		float3 target = any(next != at) ? TerrainSamplePosition(patch, page, corner, pageCell, next * stride) : vertex;
		// vertices sharing a target should move alike (no fold)
		float slide = TerrainSlide(error, level + k, target);
		weight *= k == 0u && level == pageLevel ? max(slide, 1.0 - page.arrival) : slide;
		if (weight <= 0.0) {
			break;
		}
		position += weight * (target - vertex);
		sample += weight * (float2(next) - float2(at)) * float(stride);
		vertex = target;
		at = next;
	}
	float reach = (gTerrain.flags & TERRAIN_FLAG_ORTHOGRAPHIC) != 0u ? 1.0 : length(position - gTerrain.viewpointRWS);
	// 3 pixel errors at vertex distance (1.5 per side in a slide)
	position.y -= skirt ? min(patch.skirt, 3.0 * reach / gTerrain.errorScale) : 0.0;

	TerrainVaryings output;
	output.positionRWS = position;
	output.positionCS = ShalltearClipFromRWS(position);
	output.pageCell = sample;
	output.page = patch.page;
	output.level = level;
	return output;
}

#endif
