#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull off
#pragma shalltear_depth_program clip
#pragma shalltear_default detailTexture white

#define TERRAIN_DETAIL_MEMBERS float4 flatColor;
#include "Terrain/TerrainDetailGrass.hlsli"

DetailVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	return TerrainDetailGrassVertex(vertexId, instance);
}

#if !defined(SHALLTEAR_DEPTH_PROGRAM) && !defined(SHALLTEAR_DEPTH_NO_COLOR) && !defined(SHALLTEAR_DEPTH_VALUE)

float4 PSMain(DetailVaryings input) : SV_Target0 {
	return float4(DetailTexel(input).rgb * flatColor.rgb, 1.0);
}

#endif
