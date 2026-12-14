#pragma shalltear_blend opaque
#pragma shalltear_depth test_write
#pragma shalltear_cull back
#pragma shalltear_depth_program clip
#pragma shalltear_hint healthyColor hidden
#pragma shalltear_hint dryColor hidden
#pragma shalltear_hint sizeRange hidden
#pragma shalltear_hint alignToGround hidden
#pragma shalltear_hint bending hidden

#include "Shading.hlsli"
#include "Fog.hlsli"
#include "Terrain/TerrainDetail.hlsli"

// must match MeshVertex (52 B)
struct DetailMeshVertex {
	float3 position;
	float u;
	float3 normal;
	float v;
	float3 tangent;
	float tangentSign;
	uint color;
};

struct DetailMeshVaryings {
	float4 positionCS : SV_Position;
	float3 positionRWS : TEXCOORD0;
	float3 normalWS : TEXCOORD1;
	float3 tint : TEXCOORD2;
};

float3 DetailMeshTurn(float3 value, float cosine, float sine, float3 up) {
	float3 turned = float3(value.x * cosine - value.z * sine, value.y, value.x * sine + value.z * cosine);
	float3 across = normalize(cross(up, float3(0.0, 0.0, 1.0)));
	float3 ahead = cross(across, up);
	return across * turned.x + up * turned.y + ahead * turned.z;
}

DetailMeshVaryings VSMain(uint vertexId : SV_VertexID, uint instance : SV_InstanceID) {
	DetailMeshVaryings output = (DetailMeshVaryings)0;
	TerrainDetail detail = TerrainDetailLoad(instance);
	float scale = TerrainDetailFade(detail);
	if (scale <= 0.0) {
		output.positionCS = TerrainDetailHidden();
		return output;
	}
	uint index = SHALLTEAR_LOAD(uint, ShalltearAddressAdd(gDetail.indices, (gDetail.firstIndex + vertexId) * 4u), 4);
	DetailMeshVertex vertex = SHALLTEAR_LOAD(DetailMeshVertex, ShalltearAddressAdd(gDetail.vertices, index * 52u), 4);
	float3 up = normalize(lerp(float3(0.0, 1.0, 0.0), detail.groundNormal, alignToGround));
	float cosine = cos(detail.angle);
	float sine = sin(detail.angle);
	float3 local = vertex.position * float3(detail.width, detail.tall, detail.width) * scale;
	float wave;
	float3 sway = TerrainDetailWind(detail.baseRWS, detail.tall * scale, wave);
	float rise = saturate(vertex.position.y);
	float3 positionRWS = detail.baseRWS + DetailMeshTurn(local, cosine, sine, up) + sway * (rise * rise);
	output.positionCS = ShalltearClipFromRWS(positionRWS);
	output.positionRWS = positionRWS;
	output.normalWS = DetailMeshTurn(vertex.normal, cosine, sine, up);
	float4 color = float4(float(vertex.color & 0xFFu), float((vertex.color >> 8u) & 0xFFu), float((vertex.color >> 16u) & 0xFFu), 255.0) / 255.0;
	output.tint = color.rgb * TerrainDetailTint(detail, wave);
	return output;
}

#if defined(SHALLTEAR_DEPTH_NO_COLOR)

void PSMain(DetailMeshVaryings input) {
}

#elif defined(SHALLTEAR_DEPTH_VALUE)

uint PSMain(DetailMeshVaryings input) : SV_Target0 {
	return 0u;
}

#elif defined(SHALLTEAR_DEPTH_PROGRAM)

float4 PSMain(DetailMeshVaryings input) : SV_Target0 {
	return float4(normalize(input.normalWS) * 0.5 + 0.5, 1.0);
}

#else

float4 PSMain(DetailMeshVaryings input) : SV_Target0 {
	float3 normalWS = normalize(input.normalWS);
	float3 positionWS = input.positionRWS + sltCameraPosition;
	ShalltearSurface surface = ShalltearDefaultSurface();
	surface.baseColor = input.tint;
	surface.roughness = 1.0 - smoothness;

	ShalltearSurfaceInput surfaceInput = (ShalltearSurfaceInput)0;
	surfaceInput.positionWS = positionWS;
	surfaceInput.normalWS = normalWS;
	surfaceInput.tangentWS = float4(1.0, 0.0, 0.0, 1.0);
	surfaceInput.uv = float2(0.0, 0.0);
	surfaceInput.color = float4(1.0, 1.0, 1.0, 1.0);
	surfaceInput.viewDirectionWS = ShalltearViewDirectionRWS(input.positionRWS);
	surfaceInput.positionSS = input.positionCS.xy;
	surfaceInput.isFrontFace = true;
	surfaceInput.objectToWorld = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
	surfaceInput.worldToObject = surfaceInput.objectToWorld;

	float4 color = float4(ShalltearShadeSurfaceRWS(surfaceInput, input.positionRWS, surface, normalWS, 1.0, gDetail.drawLayers), 1.0);
	return ShalltearExpose(ShalltearApplyFog(color, positionWS, SHALLTEAR_BLEND_OPAQUE), SHALLTEAR_BLEND_OPAQUE);
}

#endif
