// never drawn (importer checks its reads)
#define SHALLTEAR_CASTER_INPUTS

#include "Surface.hlsli"
#include "Brdf.hlsli"

#include SHALLTEAR_SURFACE_FILE

#include "Vertex.hlsli"

#ifdef SHALLTEAR_VERTEX_FUNCTION
// must match MOVED_VERTICES_SET in SpirvCasterInputs.cpp
[[vk::binding(0, 3)]] cbuffer ShalltearMovedVertices { float sltMovedVertices; };
#else
static const float sltMovedVertices = 1.0;
#endif

#if defined(SHALLTEAR_ALPHA_CLIP) && SHALLTEAR_INTERPOLATORS_TOTAL > 0
ShalltearVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	ShalltearVaryings output = ShalltearCasterVaryings(vertexId, instance);
	output.positionCS.w = sltMovedVertices;
	return output;
}
#else
float4 VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) : SV_Position {
	return float4(ShalltearCasterVaryings(vertexId, instance).positionCS.xyz, sltMovedVertices);
}
#endif

float PSMain(ShalltearVaryings input, bool isFrontFace : SV_IsFrontFace) : SV_Target0 {
	ShalltearSurface surface = ShalltearDefaultSurface();
	ShalltearSurfaceFunction(ShalltearBuildPixelSurfaceInput(input, isFrontFace), surface);
	return surface.alpha;
}
