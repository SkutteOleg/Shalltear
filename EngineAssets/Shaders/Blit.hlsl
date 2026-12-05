#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

#include "ShalltearBufferAccess.hlsli"

[[vk::binding(0, 1)]] Texture2D sltSource;
[[vk::binding(1, 1)]] SamplerState sltSourceSampler;

// mirrored by GPUBlitPush in RenderSystem.cpp
struct ShalltearBlitPush {
	uint turns;
};

SLT_PUSH_CONSTANT(ShalltearBlitPush, gBlit)

struct VSOutput {
	float4 positionCS : SV_Position;
	float2 uv : TEXCOORD0;
};

// destination uv -> source uv, source turned clockwise by turns quarters
float2 TurnBack(float2 uv, uint turns) {
	if (turns == 1) {
		return float2(uv.y, 1.0 - uv.x);
	}
	if (turns == 2) {
		return 1.0 - uv;
	}
	if (turns == 3) {
		return float2(1.0 - uv.y, uv.x);
	}
	return uv;
}

VSOutput VSMain(uint vertexId : SV_VertexID) {
	VSOutput output;
	float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
	output.positionCS = float4(corner * 2.0 - 1.0, 0.0, 1.0);
	output.uv = TurnBack(float2(corner.x, 1.0 - corner.y), gBlit.turns);
	return output;
}

float4 PSMain(VSOutput input) : SV_Target {
	return sltSource.Sample(sltSourceSampler, input.uv);
}
