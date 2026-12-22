#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

#include "ShalltearAddress.hlsli"

// must match GPUMomentResolvePush in RenderSystem.cpp
struct ShalltearMomentResolvePush {
	int2 tileOrigin;
	int2 tileSize;
	float positiveExponent;
	float negativeExponent;
	int radius;
	uint samples;
};
SHALLTEAR_PUSH_BLOCK(ShalltearMomentResolvePush, gResolve)

// must match largest momentSamples in RenderSystem.cpp
#define SHALLTEAR_MOMENT_SAMPLES 4

[[vk::binding(0, 1)]] Texture2DMS<float> sltMomentDepth;
[[vk::binding(1, 1)]] SamplerState sltMomentSampler;

float4 VSMain(uint vertexId : SV_VertexID) : SV_Position {
	float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
	return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

float4 ShalltearTexelMoments(int2 texel) {
	int2 at = clamp(texel, int2(0, 0), gResolve.tileSize - 1);
	float4 sum = float4(0.0, 0.0, 0.0, 0.0);
	[unroll] for (uint s = 0; s < SHALLTEAR_MOMENT_SAMPLES; ++s) {
		// reverse Z (1 near) mapped to -1 near, +1 far
		float depth = 1.0 - 2.0 * sltMomentDepth.Load(at, s & (gResolve.samples - 1));
		float positive = exp(gResolve.positiveExponent * depth);
		float negative = -exp(-gResolve.negativeExponent * depth);
		sum += float4(positive, positive * positive, negative, negative * negative);
	}
	return sum;
}

// 1 corner of box loaded per pixel (rest from quad neighbors)
float4 PSMain(float4 positionCS : SV_Position) : SV_Target {
	int2 pixel = int2(positionCS.xy);
	int2 outward = (pixel & 1) * 2 - 1;
	int radius = gResolve.radius;
	float4 sum = float4(0.0, 0.0, 0.0, 0.0);
	float4 forX = sum;
	float4 forY = sum;
	float4 forDiagonal = sum;
	for (int y = 0; y <= radius; ++y) {
		for (int x = 0; x <= radius; ++x) {
			float4 moments = ShalltearTexelMoments(pixel - gResolve.tileOrigin + outward * int2(x, y));
			sum += moments;
			forX += x < radius ? moments : 0.0;
			forY += y < radius ? moments : 0.0;
			forDiagonal += x < radius && y < radius ? moments : 0.0;
		}
	}
	if (radius > 0) {
		float2 across = -float2(outward);
		forY += forDiagonal + across.x * ddx_fine(forDiagonal);
		sum += forX + across.x * ddx_fine(forX);
		sum += forY + across.y * ddy_fine(forY);
	}
	int side = 2 * radius + 1;
	return sum / float(side * side * SHALLTEAR_MOMENT_SAMPLES);
}
