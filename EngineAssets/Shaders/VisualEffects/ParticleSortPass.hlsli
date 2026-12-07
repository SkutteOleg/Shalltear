#ifndef SHALLTEAR_PARTICLE_SORT_PASS_HLSLI
#define SHALLTEAR_PARTICLE_SORT_PASS_HLSLI

#include "ShalltearAddress.hlsli"
#include "VisualEffects/ParticleOrder.hlsli"

SHALLTEAR_RW_BUFFER(sltSortKeys, 0, 0)
SHALLTEAR_RW_BUFFER(sltSortOrder, 1, 0)

struct SltParticleSortFrame {
	uint count;
	uint size;
	uint source;
	uint last;
	uint order;
};
SHALLTEAR_PUSH_BLOCK(SltParticleSortFrame, sltSort)

#define SLT_PARTICLE_SORT_LOCAL 1024
#define SLT_PARTICLE_SORT_LOCAL_THREADS 256
#define SLT_PARTICLE_SORT_MERGE_THREADS 256
#define SLT_PARTICLE_SORT_MERGE_GROUPS 32768

uint2 SltParticleSortLoad(uint side, uint at) {
	return sltSortKeys.Load2((side * sltSort.count + at) * 8);
}

void SltParticleSortWrite(uint side, uint at, uint2 entry) {
	if (sltSort.last != 0) {
		sltSortOrder.Store((sltSort.order + at) * 4, entry.y);
	} else {
		sltSortKeys.Store2((side * sltSort.count + at) * 8, entry);
	}
}

#endif
