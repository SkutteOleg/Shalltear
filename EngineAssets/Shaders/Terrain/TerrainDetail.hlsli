#ifndef SHALLTEAR_TERRAIN_DETAIL_HLSLI
#define SHALLTEAR_TERRAIN_DETAIL_HLSLI

// records must match Source/Terrain/Private/Details/DetailFormat.h

#include "ShalltearAddress.hlsli"
#if !defined(TERRAIN_DETAIL_KERNEL)
#include "ShalltearCommon.hlsli"
#endif

#define TERRAIN_DETAIL_CHUNK 256u
#define TERRAIN_DETAIL_PLACE_STEPS 2048.0
#define TERRAIN_DETAIL_SLOPE_SCALE 32.0
#define TERRAIN_DETAIL_CHUNK_BITS 20u
#define TERRAIN_DETAIL_EMPTY 1u
#define TERRAIN_DETAIL_FADE_BAND 0.125

struct TerrainDetailPush {
	ShalltearAddress instances;
	ShalltearAddress entries;
	ShalltearAddress records;
	ShalltearAddress vertices;
	ShalltearAddress indices;
	float spacing;
	float fadeStart;
	float3 viewpointRWS;
	float fadeEnd;
	float densityScale;
	float windSpeed;
	float windSize;
	float windBending;
	float3 windTint;
	uint drawLayers;
	uint firstIndex;
	uint flags;
};

#if defined(TERRAIN_DETAIL_KERNEL)

static TerrainDetailPush gDetail;
static float4 healthyColor;
static float4 dryColor;
static float4 sizeRange;
static float alignToGround;
static float bending;

#else

SHALLTEAR_PUSH_BLOCK(TerrainDetailPush, gDetail)

// extra members of project's shader, defined before include
#ifndef TERRAIN_DETAIL_MEMBERS
#define TERRAIN_DETAIL_MEMBERS
#endif

[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {
	float4 healthyColor;
	float4 dryColor;
	// min width, max width, min height, max height
	float4 sizeRange;
	float alignToGround;
	float bending;
	float smoothness;
	TERRAIN_DETAIL_MEMBERS
};

#endif

struct TerrainDetailWords {
	uint place;
	uint height;
	uint shape;
	uint rest;
};

struct TerrainDetailRecord {
	float3 originRWS;
	uint reserved;
};

struct TerrainDetail {
	float3 baseRWS;
	float3 groundNormal;
	float angle;
	float width;
	float tall;
	float tint;
	float threshold;
	bool empty;
};

TerrainDetail TerrainDetailLoad(uint instance) {
	uint entry = SHALLTEAR_LOAD(uint, ShalltearAddressAdd(gDetail.entries, (instance / TERRAIN_DETAIL_CHUNK) * 4u), 4);
	uint chunk = entry & ((1u << TERRAIN_DETAIL_CHUNK_BITS) - 1u);
	uint slot = chunk * TERRAIN_DETAIL_CHUNK + instance % TERRAIN_DETAIL_CHUNK;
	TerrainDetailWords words = SHALLTEAR_LOAD(TerrainDetailWords, ShalltearAddressAdd(gDetail.instances, slot * 16u), 4);
	TerrainDetailRecord record = SHALLTEAR_LOAD(TerrainDetailRecord, ShalltearAddressAdd(gDetail.records, (entry >> TERRAIN_DETAIL_CHUNK_BITS) * 16u), 4);

	TerrainDetail detail;
	float2 place = float2(float(words.place & 0xFFFFu), float(words.place >> 16u)) * (gDetail.spacing / TERRAIN_DETAIL_PLACE_STEPS);
	detail.baseRWS = record.originRWS + float3(place.x, asfloat(words.height), place.y);
	int slopeX = int(words.rest << 16u) >> 24;
	int slopeZ = int(words.rest << 8u) >> 24;
	detail.groundNormal = normalize(float3(-float(slopeX), TERRAIN_DETAIL_SLOPE_SCALE, -float(slopeZ)));
	detail.angle = float(words.shape & 0xFFu) * (6.28318530718 / 256.0);
	detail.width = lerp(sizeRange.x, sizeRange.y, float((words.shape >> 8u) & 0xFFu) / 255.0);
	detail.tall = lerp(sizeRange.z, sizeRange.w, float((words.shape >> 16u) & 0xFFu) / 255.0);
	detail.tint = float(words.shape >> 24u) / 255.0;
	detail.threshold = (float(words.rest & 0xFFu) + 0.5) / 256.0;
	detail.empty = ((words.rest >> 24u) & TERRAIN_DETAIL_EMPTY) != 0u;
	return detail;
}

float TerrainDetailFade(TerrainDetail detail) {
	if (detail.empty) {
		return 0.0;
	}
	float distance = length(detail.baseRWS - gDetail.viewpointRWS);
	float limit = gDetail.densityScale * saturate((gDetail.fadeEnd - distance) / max(gDetail.fadeEnd - gDetail.fadeStart, 1e-3));
	return saturate((limit - detail.threshold) / TERRAIN_DETAIL_FADE_BAND);
}

float3 TerrainDetailWindWS(float3 baseWS, float time, float tall, out float wave) {
	float wavelength = max(gDetail.windSize, 0.01) * 24.0;
	float phase = dot(baseWS.xz, float2(0.8, 0.6)) / wavelength - time * gDetail.windSpeed * 6.0;
	wave = sin(phase) * 0.5 + 0.5;
	return float3(0.8, 0.0, 0.6) * ((wave - 0.3) * gDetail.windBending * bending * tall * 0.6);
}

#if !defined(TERRAIN_DETAIL_KERNEL)

float3 TerrainDetailWind(float3 baseRWS, float tall, out float wave) {
	return TerrainDetailWindWS(baseRWS + sltCameraPosition, ShalltearTimeParameters().x, tall, wave);
}

#endif

float3 TerrainDetailTint(TerrainDetail detail, float wave) {
	float3 color = lerp(healthyColor.rgb, dryColor.rgb, detail.tint);
	return lerp(color, color * gDetail.windTint, wave * gDetail.windBending * bending);
}

float4 TerrainDetailHidden() {
	return float4(2.0, 2.0, 2.0, 1.0);
}

#endif
