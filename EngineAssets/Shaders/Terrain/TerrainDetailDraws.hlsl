#pragma shalltear_kernel

#define TERRAIN_DETAIL_KERNEL
#include "InstanceDraws.hlsli"
#include "Terrain/TerrainDetail.hlsli"

// must match GPUDetailDraws in Source/Terrain/Private/Details/DetailFormat.h
struct TerrainDetailDraws {
	float4 healthyColor;
	float4 dryColor;
	float4 sizeRange;
	float alignToGround;
	float bending;
	float time;
	uint groundNormals;
	ShalltearInstanceDrawInfo info;
	// positions in world space (not relative to camera)
	TerrainDetailPush detail;
};

struct TerrainDetailDrawsPush {
	ShalltearAddress settings;
	ShalltearAddress draws;
};

SHALLTEAR_PUSH_BLOCK(TerrainDetailDrawsPush, gDraws)

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	TerrainDetailDraws settings = SHALLTEAR_LOAD(TerrainDetailDraws, gDraws.settings, 8);
	gDetail = settings.detail;
	healthyColor = settings.healthyColor;
	dryColor = settings.dryColor;
	sizeRange = settings.sizeRange;
	alignToGround = settings.alignToGround;
	bending = settings.bending;

	TerrainDetail detail = TerrainDetailLoad(id.x);
	float scale = TerrainDetailFade(detail);
	float3 up = normalize(lerp(float3(0.0, 1.0, 0.0), detail.groundNormal, alignToGround));
	// mesh normal (+Y) should equal ground normal
	float3 plane = settings.groundNormals != 0u ? detail.groundNormal : up;
	float3 across = normalize(cross(plane, float3(0.0, 0.0, 1.0)));
	float3 ahead = cross(across, plane);
	float cosine = cos(detail.angle);
	float sine = sin(detail.angle);
	float wave;
	float3 sway = TerrainDetailWindWS(detail.baseRWS, settings.time, detail.tall * scale, wave);

	ShalltearInstance instance;
	instance.axisX = (across * cosine + ahead * sine) * (detail.width * scale);
	instance.axisY = up * (detail.tall * scale) + sway;
	instance.axisZ = (ahead * cosine - across * sine) * (detail.width * scale);
	instance.positionWS = detail.baseRWS;
	instance.color = float4(TerrainDetailTint(detail, wave), 1.0);
	ShalltearStoreInstanceDraw(gDraws.draws, id.x, instance, settings.info);
}
