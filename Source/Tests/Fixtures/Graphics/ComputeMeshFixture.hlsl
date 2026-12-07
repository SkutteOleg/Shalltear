#pragma shalltear_kernel
#include "ShalltearAddress.hlsli"

// A KERNEL READING A MESH BY ADDRESS (VisualEffects.md §9.15): for each of the
// first `count` indices, the index itself and the x of the position it names -
// the first float of a 52-byte MeshVertex - stored as two words per index:
// what FramePassTest reads back to see that a mesh's indices reach a kernel
// through MeshAsset::indexBufferAddress
SHALLTEAR_RW_BUFFER(values, 0, 0)

struct MeshPush {
	ShalltearAddress vertices;
	ShalltearAddress indices;
	uint count;
	uint padding;
};
SHALLTEAR_PUSH_BLOCK(MeshPush, push)

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= push.count) {
		return;
	}
	const uint index = SHALLTEAR_LOAD(uint, ShalltearAddressAdd(push.indices, ShalltearAddressOffset(id.x) * 4), 4);
	const float x = SHALLTEAR_LOAD(float, ShalltearAddressAdd(push.vertices, ShalltearAddressOffset(index) * 52), 4);
	values.Store2(id.x * 8, uint2(index, asuint(x)));
}
