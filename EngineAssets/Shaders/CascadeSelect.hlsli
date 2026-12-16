#ifndef SHALLTEAR_CASCADE_SELECT_HLSLI
#define SHALLTEAR_CASCADE_SELECT_HLSLI

#include "ShalltearCommon.hlsli"

#define SHALLTEAR_SHADOW_MAP_STRIDE 128
#define SHALLTEAR_SHADOW_MAP_FAR_OFFSET 80
#define SHALLTEAR_SHADOW_MAP_COLUMN_OFFSET 112

float ShalltearCascadeFar(uint index) {
	return SHALLTEAR_LOAD(float,
		ShalltearAddressAdd(ShalltearAddressAdd(sltShadowMapAddress, ShalltearAddressOffset(index) * SHALLTEAR_SHADOW_MAP_STRIDE),
							SHALLTEAR_SHADOW_MAP_FAR_OFFSET),
		4);
}

uint ShalltearCascadeIndexOf(uint firstMap, uint count, float viewDepth) {
	for (uint i = 0; i < count; ++i) {
		if (viewDepth <= ShalltearCascadeFar(firstMap + i)) {
			return i;
		}
	}
	return count;
}

uint ShalltearCascadeOf(float viewDepth) {
	return ShalltearCascadeIndexOf(0, (uint)sltShadowCascadeCount, viewDepth);
}

#endif
