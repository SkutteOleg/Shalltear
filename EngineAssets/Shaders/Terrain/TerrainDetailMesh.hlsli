#ifndef SHALLTEAR_TERRAIN_DETAIL_MESH_HLSLI
#define SHALLTEAR_TERRAIN_DETAIL_MESH_HLSLI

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
	float2 uv : TEXCOORD3;
};

float3 DetailMeshTurn(float3 value, float cosine, float sine, float3 up) {
	float3 turned = float3(value.x * cosine - value.z * sine, value.y, value.x * sine + value.z * cosine);
	float3 across = normalize(cross(up, float3(0.0, 0.0, 1.0)));
	float3 ahead = cross(across, up);
	return across * turned.x + up * turned.y + ahead * turned.z;
}

DetailMeshVaryings TerrainDetailMeshVertex(uint vertexId, uint instance) {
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
	output.uv = float2(vertex.u, vertex.v);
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

#endif

#endif
