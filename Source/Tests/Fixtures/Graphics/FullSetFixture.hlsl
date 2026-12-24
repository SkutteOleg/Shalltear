#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

[[vk::binding(0, 0)]] SamplerState sampler0;
[[vk::binding(1, 0)]] SamplerState sampler1;
[[vk::binding(2, 0)]] SamplerState sampler2;
[[vk::binding(3, 0)]] SamplerState sampler3;
[[vk::binding(4, 0)]] SamplerState sampler4;
[[vk::binding(5, 0)]] SamplerState sampler5;
[[vk::binding(6, 0)]] SamplerState sampler6;
[[vk::binding(7, 0)]] SamplerState sampler7;
[[vk::binding(8, 0)]] Texture2D ramp0;
[[vk::binding(9, 0)]] Texture2D ramp1;
[[vk::binding(10, 0)]] Texture2D ramp2;
[[vk::binding(11, 0)]] Texture2D ramp3;
[[vk::binding(12, 0)]] Texture2D ramp4;
[[vk::binding(13, 0)]] Texture2D ramp5;
[[vk::binding(14, 0)]] Texture2D ramp6;
[[vk::binding(15, 0)]] Texture2D ramp7;
[[vk::binding(16, 0)]] Texture2D ramp8;
[[vk::binding(17, 0)]] Texture2D ramp9;
[[vk::binding(18, 0)]] Texture2D ramp10;
[[vk::binding(19, 0)]] Texture2D ramp11;

struct VSOutput {
	float4 positionCS : SV_Position;
	float2 uv : TEXCOORD0;
};

VSOutput VSMain(uint vertexId : SV_VertexID) {
	VSOutput output;
	float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
	output.positionCS = float4(corner * 2.0 - 1.0, 0.0, 1.0);
	output.uv = float2(corner.x, 1.0 - corner.y);
	return output;
}

float4 PSMain(VSOutput input) : SV_Target {
	const float2 middle = float2(0.5, 0.5);
	switch (uint(input.uv.x * 12.0)) {
	case 0:
		return ramp0.SampleLevel(sampler0, middle, 0.0);
	case 1:
		return ramp1.SampleLevel(sampler1, middle, 0.0);
	case 2:
		return ramp2.SampleLevel(sampler2, middle, 0.0);
	case 3:
		return ramp3.SampleLevel(sampler3, middle, 0.0);
	case 4:
		return ramp4.SampleLevel(sampler4, middle, 0.0);
	case 5:
		return ramp5.SampleLevel(sampler5, middle, 0.0);
	case 6:
		return ramp6.SampleLevel(sampler6, middle, 0.0);
	case 7:
		return ramp7.SampleLevel(sampler7, middle, 0.0);
	case 8:
		return ramp8.SampleLevel(sampler0, middle, 0.0);
	case 9:
		return ramp9.SampleLevel(sampler1, middle, 0.0);
	case 10:
		return ramp10.SampleLevel(sampler2, middle, 0.0);
	case 11:
		return ramp11.SampleLevel(sampler3, middle, 0.0);
	default:
		return float4(0.0, 0.0, 0.0, 0.0);
	}
}
