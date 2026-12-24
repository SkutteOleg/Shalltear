#pragma shalltear_kernel
#include "ShalltearAddress.hlsli"

[[vk::binding(0, 0)]] Texture2D ramp0;
[[vk::binding(1, 0)]] Texture2D ramp1;
[[vk::binding(2, 0)]] Texture2D ramp2;
[[vk::binding(3, 0)]] Texture2D ramp3;
[[vk::binding(4, 0)]] Texture2D ramp4;
[[vk::binding(5, 0)]] Texture2D ramp5;
[[vk::binding(6, 0)]] Texture2D ramp6;
[[vk::binding(7, 0)]] Texture2D ramp7;
[[vk::binding(8, 0)]] SamplerState sampler0;
[[vk::binding(9, 0)]] SamplerState sampler1;
[[vk::binding(10, 0)]] SamplerState sampler2;
[[vk::binding(11, 0)]] SamplerState sampler3;
[[vk::binding(12, 0)]] SamplerState sampler4;
[[vk::binding(13, 0)]] SamplerState sampler5;
[[vk::binding(14, 0)]] SamplerState sampler6;
[[vk::binding(15, 0)]] SamplerState sampler7;
SHALLTEAR_RW_BUFFER(addends, 16, 0)
SHALLTEAR_RW_BUFFER(values, 17, 0)

uint RedOf(uint index) {
	const float2 middle = float2(0.5, 0.5);
	float red = 0.0;
	switch (index) {
	case 0:
		red = ramp0.SampleLevel(sampler0, middle, 0.0).r;
		break;
	case 1:
		red = ramp1.SampleLevel(sampler1, middle, 0.0).r;
		break;
	case 2:
		red = ramp2.SampleLevel(sampler2, middle, 0.0).r;
		break;
	case 3:
		red = ramp3.SampleLevel(sampler3, middle, 0.0).r;
		break;
	case 4:
		red = ramp4.SampleLevel(sampler4, middle, 0.0).r;
		break;
	case 5:
		red = ramp5.SampleLevel(sampler5, middle, 0.0).r;
		break;
	case 6:
		red = ramp6.SampleLevel(sampler6, middle, 0.0).r;
		break;
	case 7:
		red = ramp7.SampleLevel(sampler7, middle, 0.0).r;
		break;
	default:
		break;
	}
	return uint(red * 255.0 + 0.5);
}

[numthreads(8, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	values.Store(id.x * 4, RedOf(id.x) + addends.Load(id.x * 4));
}
