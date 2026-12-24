#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

[[vk::binding(0, 0)]] Texture2D flat;
[[vk::binding(1, 0)]] Texture2DArray layers;
[[vk::binding(2, 0)]] TextureCube cube;
[[vk::binding(3, 0)]] TextureCubeArray cubes;
[[vk::binding(4, 0)]] Texture3D volume;
[[vk::binding(5, 0)]] Texture2D<uint> ids;
[[vk::binding(6, 0)]] Texture2DMS<float4> samples;
[[vk::binding(7, 0)]] SamplerState linearSampler;
[[vk::binding(8, 0)]] cbuffer Block {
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
	float4 sum = flat.SampleLevel(linearSampler, input.uv, 0.0);
	sum += layers.SampleLevel(linearSampler, float3(input.uv, 0.0), 0.0);
	sum += cube.SampleLevel(linearSampler, float3(input.uv, 1.0), 0.0);
	sum += cubes.SampleLevel(linearSampler, float4(input.uv, 1.0, 0.0), 0.0);
	sum += volume.SampleLevel(linearSampler, float3(input.uv, 0.5), 0.0);
	sum += float(ids.Load(int3(0, 0, 0)));
	sum += samples.Load(int2(0, 0), 0);
	sum += tint;
	return float4(1.0, sum.g, sum.b, 1.0) + float4(0.0, sum.a, sum.r, 0.0);
}
