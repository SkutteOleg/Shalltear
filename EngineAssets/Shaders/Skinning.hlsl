#pragma shalltear_kernel
#include "ShalltearCommon.hlsli"

// must match GPUSkinningPush in Skinning.h
struct ShalltearSkinningPush {
	ShalltearAddress source;
	ShalltearAddress output;
	ShalltearAddress influences;
	ShalltearAddress matrices;
	ShalltearAddress morphRanges;
	ShalltearAddress morphDeltas;
	ShalltearAddress frameScales;
	uint vertexCount;
	uint influenceCount;
	uint jointCount;
	uint flags;
};
SHALLTEAR_PUSH_BLOCK(ShalltearSkinningPush, gSkin)

#define SHALLTEAR_SKINNING_GROUP_SIZE 64u
#define SHALLTEAR_SKINNING_ROW (65535u * SHALLTEAR_SKINNING_GROUP_SIZE)
#define SHALLTEAR_SKINNING_RENORMALIZE 1u
#define SHALLTEAR_MORPH_DELTA_STRIDE 32
#define SHALLTEAR_INFLUENCE_STRIDE 24

float3 SkinningNormalize(float3 v) {
	float size = sqrt(dot(v, v));
	if (size > 1e-5) {
		return v / size;
	}
	return float3(0.0, 0.0, 0.0);
}

[numthreads(SHALLTEAR_SKINNING_GROUP_SIZE, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	uint index = id.y * SHALLTEAR_SKINNING_ROW + id.x;
	if (index >= gSkin.vertexCount) {
		return;
	}
	ShalltearVertex vertex = ShalltearLoadVertex(gSkin.source, index);

	if (!ShalltearAddressIsNull(gSkin.frameScales)) {
		uint2 range = SHALLTEAR_LOAD(uint2, ShalltearAddressAdd(gSkin.morphRanges, ShalltearAddressOffset(index) * 8), 8);
		for (uint entry = range.x; entry < range.x + range.y; ++entry) {
			ShalltearAddress at = ShalltearAddressAdd(gSkin.morphDeltas, ShalltearAddressOffset(entry) * SHALLTEAR_MORPH_DELTA_STRIDE);
			float4 position = SHALLTEAR_LOAD(float4, at, 16);
			float scale = SHALLTEAR_LOAD(float, ShalltearAddressAdd(gSkin.frameScales, ShalltearAddressOffset(asuint(position.w)) * 4), 4);
			if (scale != 0.0) {
				vertex.position += position.xyz * scale;
				vertex.normal += SHALLTEAR_LOAD(float4, ShalltearAddressAdd(at, 16), 16).xyz * scale;
			}
		}
		if ((gSkin.flags & SHALLTEAR_SKINNING_RENORMALIZE) != 0) {
			vertex.normal = SkinningNormalize(vertex.normal);
		}
	}

	if (!ShalltearAddressIsNull(gSkin.matrices) && index < gSkin.influenceCount) {
		ShalltearAddress at = ShalltearAddressAdd(gSkin.influences, ShalltearAddressOffset(index) * SHALLTEAR_INFLUENCE_STRIDE);
		uint2 packed = SHALLTEAR_LOAD(uint2, at, 8);
		float4 weights = SHALLTEAR_LOAD(float4, ShalltearAddressAdd(at, 8), 8);
		uint joints[4] = {packed.x & 0xFFFFu, packed.x >> 16, packed.y & 0xFFFFu, packed.y >> 16};

		float4 column0 = float4(0.0, 0.0, 0.0, 0.0);
		float4 column1 = float4(0.0, 0.0, 0.0, 0.0);
		float4 column2 = float4(0.0, 0.0, 0.0, 0.0);
		float4 column3 = float4(0.0, 0.0, 0.0, 0.0);
		float total = 0.0;
		for (uint k = 0; k < 4; ++k) {
			float weight = weights[k];
			if (weight == 0.0 || joints[k] >= gSkin.jointCount) {
				continue;
			}
			ShalltearAddress matrix = ShalltearAddressAdd(gSkin.matrices, ShalltearAddressOffset(joints[k]) * 64);
			column0 += SHALLTEAR_LOAD(float4, matrix, 16) * weight;
			column1 += SHALLTEAR_LOAD(float4, ShalltearAddressAdd(matrix, 16), 16) * weight;
			column2 += SHALLTEAR_LOAD(float4, ShalltearAddressAdd(matrix, 32), 16) * weight;
			column3 += SHALLTEAR_LOAD(float4, ShalltearAddressAdd(matrix, 48), 16) * weight;
			total += weight;
		}

		if (total > 0.0) {
			if (total != 1.0) {
				float rescale = 1.0 / total;
				column0 *= rescale;
				column1 *= rescale;
				column2 *= rescale;
				column3 *= rescale;
			}
			float3 position = vertex.position;
			float3 normal = vertex.normal;
			float3 tangent = vertex.tangent.xyz;
			vertex.position = (column0 * position.x + column1 * position.y + column2 * position.z + column3).xyz;
			vertex.normal = SkinningNormalize(column0.xyz * normal.x + column1.xyz * normal.y + column2.xyz * normal.z);
			vertex.tangent.xyz = column0.xyz * tangent.x + column1.xyz * tangent.y + column2.xyz * tangent.z;
		}
	}

	ShalltearAddress output = ShalltearAddressAdd(gSkin.output, ShalltearAddressOffset(index) * SHALLTEAR_VERTEX_STRIDE);
	SHALLTEAR_STORE(float4, output, float4(vertex.position, vertex.u), 4);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(output, 16), float4(vertex.normal, vertex.v), 4);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(output, 32), vertex.tangent, 4);
	SHALLTEAR_STORE(uint, ShalltearAddressAdd(output, 48), vertex.color, 4);
}
