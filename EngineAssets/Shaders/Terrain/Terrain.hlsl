#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip value
#pragma shalltear_keyword TERRAIN_NO_HOLES
#pragma shalltear_hint TERRAIN_NO_HOLES hidden
#pragma shalltear_keyword TERRAIN_BRUSH
#pragma shalltear_hint TERRAIN_BRUSH hidden
#pragma shalltear_hint brushPlace hidden
#pragma shalltear_hint brushTint hidden
#pragma shalltear_hint brushMask hidden

#include "Shading.hlsli"
#include "Fog.hlsli"
#include "Decals.hlsli"
#include "Terrain/TerrainVertex.hlsli"
#include "Terrain/TerrainData.hlsli"
#include "Terrain/TerrainLayers.hlsli"
#include "Terrain/TerrainDepth.hlsli"

[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {
	float4 baseColor;
	float smoothness;
	float4 brushPlace;
	float4 brushTint;
};

[[vk::binding(13, 1)]] Texture2D<float4> brushMask;
[[vk::binding(14, 1)]] SamplerState brushMaskSampler;

TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	float3 positionDdx = ddx(input.positionRWS);
	float3 positionDdy = ddy(input.positionRWS);
	TerrainPixel pixel = TerrainPixelOf(input);
	TerrainWeights weights = TerrainPixelWeights(pixel);
#if !defined(TERRAIN_NO_HOLES)
	if (weights.coverage < 0.5) {
		discard;
	}
#endif
	float3 normalWS = TerrainPixelNormal(pixel);
	float3 positionWS = input.positionRWS + sltCameraPosition;

	TerrainPlain plain;
	plain.color = baseColor.rgb;
	plain.smoothness = smoothness;
	ShalltearSurface surface = ShalltearDefaultSurface();
	float3 shadedNormalWS = normalWS;
	TerrainShadeLayers(weights, plain, input.positionRWS, positionDdx, positionDdy, normalWS, surface, shadedNormalWS);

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

	ShalltearApplyDecals(surfaceInput, input.positionRWS, surface, shadedNormalWS, gTerrain.drawLayers, positionDdx, positionDdy);
	float4 color = float4(ShalltearShadeSurfaceRWS(surfaceInput, input.positionRWS, surface, shadedNormalWS, 1.0, gTerrain.drawLayers) + surface.emissive, 1.0);
	float4 shaded = ShalltearExpose(ShalltearApplyFog(color, positionWS, SHALLTEAR_BLEND_OPAQUE), SHALLTEAR_BLEND_OPAQUE);
#if defined(TERRAIN_BRUSH)
	float2 brushUV = (positionWS.xz - brushPlace.xy) * brushPlace.z * 0.5 + 0.5;
	if (all(brushUV >= 0.0) && all(brushUV <= 1.0)) {
		shaded.rgb = lerp(shaded.rgb, brushTint.rgb, brushMask.SampleLevel(brushMaskSampler, brushUV, 0.0).r * brushTint.a);
	}
#endif
	return shaded;
}

#endif
