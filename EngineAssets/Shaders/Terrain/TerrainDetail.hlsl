#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull off
#pragma shalltear_depth_program clip
#pragma shalltear_default detailTexture white
#pragma shalltear_hint healthyColor hidden
#pragma shalltear_hint dryColor hidden
#pragma shalltear_hint sizeRange hidden
#pragma shalltear_hint alignToGround hidden
#pragma shalltear_hint bending hidden
#pragma shalltear_hint detailTexture hidden

#include "Shading.hlsli"
#include "Fog.hlsli"
#include "Terrain/TerrainDetailGrass.hlsli"

DetailVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainDetailGrassVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float4 PSMain(DetailVaryings input) : SV_Target0 {
	float4 texel = DetailTexel(input);
	float3 normalWS = normalize(input.normalWS);
	float3 positionWS = input.positionRWS + sltCameraPosition;
	ShalltearSurface surface = ShalltearDefaultSurface();
	surface.baseColor = texel.rgb * input.tint;
	surface.roughness = 1.0 - smoothness;

	ShalltearSurfaceInput surfaceInput = (ShalltearSurfaceInput)0;
	surfaceInput.positionWS = positionWS;
	surfaceInput.normalWS = normalWS;
	surfaceInput.tangentWS = float4(1.0, 0.0, 0.0, 1.0);
	surfaceInput.uv = input.uv;
	surfaceInput.color = float4(1.0, 1.0, 1.0, 1.0);
	surfaceInput.viewDirectionWS = ShalltearViewDirectionRWS(input.positionRWS);
	surfaceInput.positionSS = input.positionCS.xy;
	surfaceInput.isFrontFace = true;
	surfaceInput.objectToWorld = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
	surfaceInput.worldToObject = surfaceInput.objectToWorld;

	float4 color = float4(ShalltearShadeSurfaceRWS(surfaceInput, input.positionRWS, surface, normalWS, 1.0, gDetail.drawLayers), 1.0);
	return ShalltearExpose(ShalltearApplyFog(color, positionWS, SHALLTEAR_BLEND_OPAQUE), SHALLTEAR_BLEND_OPAQUE);
}

#endif
