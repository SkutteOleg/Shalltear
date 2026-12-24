// never drawn (importer checks its reads)
#define SHALLTEAR_CASTER_INPUTS

#include "Surface.hlsli"
#include "Brdf.hlsli"

#include SHALLTEAR_SURFACE_FILE

#ifdef SHALLTEAR_VERTEX_FUNCTION
// must match MOVED_VERTICES_SET in SpirvCasterInputs.cpp
[[vk::binding(0, 3)]] cbuffer ShalltearMovedVertices { float sltMovedVertices; };
#endif
// should fold to 0 when no vertex moves
static float sltMoved = 1.0;

#include "Vertex.hlsli"

#if defined(SHALLTEAR_ALPHA_CLIP) && SHALLTEAR_INTERPOLATORS_TOTAL > 0
ShalltearVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	ShalltearVaryings output = ShalltearCasterVaryings(vertexId, instance);
	output.positionCS.w = sltMoved;
	return output;
}
#else
float4 VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) : SV_Position {
	const float3 position = ShalltearCasterVaryings(vertexId, instance).positionCS.xyz;
	return float4(position, sltMoved);
}
#endif

float PSMain(ShalltearVaryings input, bool isFrontFace : SV_IsFrontFace) : SV_Target0 {
	ShalltearSurface surface = ShalltearDefaultSurface();
	ShalltearSurfaceFunction(ShalltearBuildPixelSurfaceInput(input, isFrontFace), surface);
	return surface.alpha;
}
