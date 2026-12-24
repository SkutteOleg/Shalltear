#pragma shalltear_kernel
#include "ShalltearAddress.hlsli"

SHALLTEAR_RW_BUFFER(values, 0, 0)

struct FloatCheckPush {
	uint count;
};
SHALLTEAR_PUSH_BLOCK(FloatCheckPush, push)

uint Lanes(bool3 lanes) {
	uint3 bits = select(lanes, uint3(1, 2, 4), uint3(0, 0, 0));
	return bits.x | bits.y | bits.z;
}

uint Lanes(bool4 lanes) {
	return Lanes(lanes.xyz) | (lanes.w ? 8u : 0u);
}

float Input(uint i) {
	return asfloat(values.Load((i % push.count) * 4));
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	uint i = id.x;
	if (i >= push.count) {
		return;
	}
	float x = Input(i);
	float3 near = float3(x, Input(i + 1), Input(i + 2));
	float4 far = float4(Input(i + 3), x, Input(i + 5), Input(i + 7));
	uint flags = (isnan(x) ? 1u : 0u) | (isinf(x) ? 2u : 0u) | (isfinite(x) ? 4u : 0u);
	flags |= Lanes(isnan(near)) << 3 | Lanes(isinf(near)) << 6 | Lanes(isfinite(near)) << 9;
	flags |= Lanes(isnan(far)) << 12 | Lanes(isinf(far)) << 16 | Lanes(isfinite(far)) << 20;
	flags |= (all(isfinite(near)) ? 1u : 0u) << 24 | (any(isnan(far)) ? 1u : 0u) << 25;
	values.Store((push.count + i) * 4, flags);
}
