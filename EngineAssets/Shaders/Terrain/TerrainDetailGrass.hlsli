#ifndef SHALLTEAR_TERRAIN_DETAIL_GRASS_HLSLI
#define SHALLTEAR_TERRAIN_DETAIL_GRASS_HLSLI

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

DetailVaryings TerrainDetailGrassVertex(uint vertexId, uint instance) {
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

#endif

#endif
