#pragma shalltear_blend opaque
#pragma shalltear_depth test_only
#pragma shalltear_cull off
#pragma shalltear_fill wireframe
#pragma shalltear_depth_bias 1.0 2.0

#include "ShalltearCommon.hlsli"
#include "Terrain/TerrainVertex.hlsli"

[[vk::binding(0, 1)]] cbuffer ShalltearMaterial {
	float4 color;
};

TerrainVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainVertex(vertexId, instance);
}

float4 PSMain(TerrainVaryings input) : SV_Target0 {
	return float4(color.rgb, 1.0);
}
