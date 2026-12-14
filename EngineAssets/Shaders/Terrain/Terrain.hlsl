#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip value

#include "Shading.hlsli"
#include "Fog.hlsli"
#include "Decals.hlsli"
#include "Terrain/TerrainVertex.hlsli"

[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {
	float4 baseColor;
	float smoothness;
};

TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainVertex(vertexId, instance);
}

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

#else

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	float3 positionWS = input.positionRWS + sltCameraPosition;
	float3 normalWS = TerrainFlatNormal(input.positionRWS);

	ShalltearSurface surface = ShalltearDefaultSurface();
	surface.baseColor = baseColor.rgb;
	surface.roughness = 1.0 - smoothness;

	ShalltearSurfaceInput surfaceInput = (ShalltearSurfaceInput)0;
	surfaceInput.positionWS = positionWS;
	surfaceInput.normalWS = normalWS;
	surfaceInput.tangentWS = float4(1.0, 0.0, 0.0, 1.0);
	surfaceInput.uv = positionWS.xz;
	surfaceInput.color = float4(1.0, 1.0, 1.0, 1.0);
	surfaceInput.viewDirectionWS = ShalltearViewDirectionRWS(input.positionRWS);
	surfaceInput.positionSS = input.positionCS.xy;
	surfaceInput.isFrontFace = true;
	surfaceInput.objectToWorld = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
	surfaceInput.worldToObject = surfaceInput.objectToWorld;

	float3 positionDdx = ddx(input.positionRWS);
	float3 positionDdy = ddy(input.positionRWS);
	float3 shadedNormalWS = normalWS;
	ShalltearApplyDecals(surfaceInput, input.positionRWS, surface, shadedNormalWS, gTerrain.drawLayers, positionDdx, positionDdy);
	float4 color = float4(ShalltearShadeSurfaceRWS(surfaceInput, input.positionRWS, surface, shadedNormalWS, 1.0, gTerrain.drawLayers) + surface.emissive, 1.0);
	return ShalltearExpose(ShalltearApplyFog(color, positionWS, SHALLTEAR_BLEND_OPAQUE), SHALLTEAR_BLEND_OPAQUE);
}

#endif
