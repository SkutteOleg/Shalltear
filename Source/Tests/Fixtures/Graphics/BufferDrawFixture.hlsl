#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

[[vk::binding(0, 0)]] StructuredBuffer<float4> shades;

float4 VSMain(uint vertexId : SV_VertexID) : SV_Position {
	float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
	return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

float4 PSMain() : SV_Target {
	return shades[0];
}
