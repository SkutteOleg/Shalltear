#ifndef SHALLTEAR_TERRAIN_VERTEX_HLSLI
#define SHALLTEAR_TERRAIN_VERTEX_HLSLI

// records must match Source/Terrain/Private/Draw/TerrainGPU.h

#include "ShalltearAddress.hlsli"
#include "ShalltearCommon.hlsli"

#define TERRAIN_PATCH_CELLS 32u
#define TERRAIN_GRID_SIDE (TERRAIN_PATCH_CELLS + 3u)
#define TERRAIN_PAGE_SAMPLES 257u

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
};

SHALLTEAR_PUSH_BLOCK(TerrainPush, gTerrain)

struct TerrainPatch {
	float3 originRWS;
	uint page;
	// x low, z high, in page samples
	uint cell;
	uint level;
	float parentError;
	float skirt;
};

struct TerrainPage {
	ShalltearAddress heights;
	uint parent;
	// level in high half
	uint flags;
	float normalSlice;
	float weightSlice;
	float wideSlice;
	float arrival;
	uint palette;
	uint widePalette;
	float2 parentCell;
};

TerrainPatch TerrainLoadPatch(uint instance) {
	return SHALLTEAR_LOAD(TerrainPatch, ShalltearAddressAdd(gTerrain.patches, instance * 32u), 4);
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

struct TerrainVaryings {
	float4 positionCS : SV_Position;
	float3 positionRWS : TEXCOORD0;
	float2 pageCell : TEXCOORD1;
	nointerpolation uint page : TEXCOORD2;
};

TerrainVaryings TerrainVertex(uint vertexId, uint instance) {
	TerrainPatch patch = TerrainLoadPatch(instance);
	TerrainPage page = TerrainLoadPage(patch.page);
	uint pageLevel = page.flags >> 16u;
	uint stride = 1u << (patch.level - pageLevel);

	int gridX = int(vertexId % TERRAIN_GRID_SIDE) - 1;
	int gridZ = int(vertexId / TERRAIN_GRID_SIDE) - 1;
	bool skirt = gridX < 0 || gridZ < 0 || gridX > int(TERRAIN_PATCH_CELLS) || gridZ > int(TERRAIN_PATCH_CELLS);
	uint cellX = uint(clamp(gridX, 0, int(TERRAIN_PATCH_CELLS)));
	uint cellZ = uint(clamp(gridZ, 0, int(TERRAIN_PATCH_CELLS)));

	uint sampleX = (patch.cell & 0xFFFFu) + cellX * stride;
	uint sampleZ = (patch.cell >> 16u) + cellZ * stride;
	float cell = gTerrain.spacing * float(1u << patch.level);
	float3 position = patch.originRWS + float3(float(cellX) * cell, 0.0, float(cellZ) * cell);
	position.y += TerrainLoadHeight(page.heights, sampleX, sampleZ) - (skirt ? patch.skirt : 0.0);

	TerrainVaryings output;
	output.positionRWS = position;
	output.positionCS = ShalltearClipFromRWS(position);
	output.pageCell = float2(float(sampleX), float(sampleZ));
	output.page = patch.page;
	return output;
}

#endif
