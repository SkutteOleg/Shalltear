#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip

#include "Terrain/TerrainDetailMesh.hlsli"

DetailMeshVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainDetailMeshVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float4 PSMain(DetailMeshVaryings input) : SV_Target0 {
	return input.uv.x < 0.5 ? float4(1.0, 0.0, 0.0, 1.0) : float4(0.0, 1.0, 0.0, 1.0);
}

#endif
