#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip value

#include "Shading.hlsli"
#include "Fog.hlsli"
#include "Decals.hlsli"
#include "Terrain/TerrainVertex.hlsli"
#include "Terrain/TerrainData.hlsli"
#include "Terrain/TerrainDepth.hlsli"

[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {
	float4 baseColor;
	float smoothness;
};

TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	float3 positionWS = input.positionRWS + sltCameraPosition;
	float3 normalWS = TerrainPageNormal(input);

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
