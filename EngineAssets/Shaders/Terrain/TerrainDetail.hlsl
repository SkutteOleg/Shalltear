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
#include "Terrain/TerrainDetail.hlsli"

[[vk::binding(1, 1)]] Texture2D<float4> detailTexture;
[[vk::binding(2, 1)]] SamplerState detailTextureSampler;

struct DetailVaryings {
	float4 positionCS : SV_Position;
	float3 positionRWS : TEXCOORD0;
	float2 uv : TEXCOORD1;
	float3 normalWS : TEXCOORD2;
	float3 tint : TEXCOORD3;
};

DetailVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	DetailVaryings output = (DetailVaryings)0;
	TerrainDetail detail = TerrainDetailLoad(instance);
	float scale = TerrainDetailFade(detail);
	if (scale <= 0.0) {
		output.positionCS = TerrainDetailHidden();
		return output;
	}
	uint quad = vertexId / 6u;
	uint corner = vertexId % 6u;
	float2 uv = float2(corner == 1u || corner == 2u || corner == 4u ? 1.0 : 0.0, corner == 2u || corner == 4u || corner == 5u ? 1.0 : 0.0);
	float angle = detail.angle + float(quad) * 1.57079632679;
	float3 across = float3(cos(angle), 0.0, sin(angle));
	float3 up = normalize(lerp(float3(0.0, 1.0, 0.0), detail.groundNormal, alignToGround));
	float width = detail.width * scale;
	float tall = detail.tall * scale;
	float wave;
	float3 sway = TerrainDetailWind(detail.baseRWS, tall, wave);
	float3 positionRWS = detail.baseRWS + across * ((uv.x - 0.5) * width) + up * (uv.y * tall) + sway * (uv.y * uv.y);
	output.positionCS = ShalltearClipFromRWS(positionRWS);
	output.positionRWS = positionRWS;
	output.uv = float2(uv.x, 1.0 - uv.y);
	output.normalWS = detail.groundNormal;
	output.tint = TerrainDetailTint(detail, wave);
	return output;
}

float4 DetailTexel(DetailVaryings input) {
	float4 texel = detailTexture.Sample(detailTextureSampler, input.uv);
	if (texel.a < 0.5) {
		discard;
	}
	return texel;
}

#if defined(SHALLTEAR_DEPTH_NO_COLOR)

void PSMain(DetailVaryings input) {
	DetailTexel(input);
}

#elif defined(SHALLTEAR_DEPTH_VALUE)

uint PSMain(DetailVaryings input) : SV_Target0 {
	DetailTexel(input);
	return 0u;
}

#elif defined(SHALLTEAR_DEPTH_PROGRAM)

float4 PSMain(DetailVaryings input) : SV_Target0 {
	DetailTexel(input);
	return float4(normalize(input.normalWS) * 0.5 + 0.5, 1.0);
}

#else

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
