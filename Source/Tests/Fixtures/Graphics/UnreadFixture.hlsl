#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

[[vk::binding(0, 0)]] Texture2D ramp0;
[[vk::binding(1, 0)]] Texture2D ramp1;
[[vk::binding(2, 0)]] Texture2D ramp2;
[[vk::binding(3, 0)]] Texture2D ramp3;
[[vk::binding(4, 0)]] Texture2D ramp4;
[[vk::binding(5, 0)]] Texture2D ramp5;
[[vk::binding(6, 0)]] Texture2D ramp6;
[[vk::binding(7, 0)]] Texture2D ramp7;
[[vk::binding(8, 0)]] Texture2D ramp8;
[[vk::binding(9, 0)]] Texture2D ramp9;
[[vk::binding(10, 0)]] Texture2D ramp10;
[[vk::binding(11, 0)]] Texture2D ramp11;
[[vk::binding(12, 0)]] Texture2D ramp12;
[[vk::binding(13, 0)]] Texture2D ramp13;
[[vk::binding(14, 0)]] Texture2D ramp14;
[[vk::binding(15, 0)]] Texture2D ramp15;
[[vk::binding(16, 0)]] Texture2D ramp16;
[[vk::binding(17, 0)]] Texture2D ramp17;
[[vk::binding(18, 0)]] Texture2D ramp18;
[[vk::binding(19, 0)]] Texture2D ramp19;
[[vk::binding(20, 0)]] Texture2D ramp20;
[[vk::binding(21, 0)]] Texture2D ramp21;
[[vk::binding(22, 0)]] Texture2D ramp22;
[[vk::binding(23, 0)]] Texture2D ramp23;
[[vk::binding(24, 0)]] Texture2D ramp24;
[[vk::binding(25, 0)]] Texture2D ramp25;
[[vk::binding(26, 0)]] Texture2D ramp26;
[[vk::binding(27, 0)]] Texture2D ramp27;
[[vk::binding(28, 0)]] Texture2D ramp28;
[[vk::binding(29, 0)]] Texture2D ramp29;
[[vk::binding(30, 0)]] Texture2D ramp30;
[[vk::binding(31, 0)]] Texture2D ramp31;
[[vk::binding(32, 0)]] Texture2D ramp32;
[[vk::binding(33, 0)]] Texture2D ramp33;
[[vk::binding(34, 0)]] Texture2D ramp34;
[[vk::binding(35, 0)]] Texture2D ramp35;
[[vk::binding(36, 0)]] Texture2D ramp36;
[[vk::binding(37, 0)]] Texture2D ramp37;
[[vk::binding(38, 0)]] Texture2D ramp38;
[[vk::binding(39, 0)]] Texture2D ramp39;
[[vk::binding(40, 0)]] SamplerState linearSampler;
[[vk::binding(0, 2)]] cbuffer Block {
	float4 tint;
};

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
	return ramp39.SampleLevel(linearSampler, input.uv, 0.0);
}
