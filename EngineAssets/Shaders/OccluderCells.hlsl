#pragma shalltear_kernel
#include "ShalltearAddress.hlsli"

// must match GPUOccluderCellsPush in RenderSystem.cpp
struct ShalltearOccluderCellsPush {
	uint width;
	uint height;
	uint cell;
	uint stamp;
};
SHALLTEAR_PUSH_BLOCK(ShalltearOccluderCellsPush, gCells)

[[vk::binding(0, 0)]] Texture2D<float> gDepth;
[[vk::binding(2, 0)]] SamplerState gDepthSampler;
SHALLTEAR_RW_BUFFER(gResult, 1, 0)

// must match OCCLUSION_HEADER_BYTES in RenderSystem.cpp
#define SHALLTEAR_OCCLUDER_HEADER_BYTES 16u

struct ShalltearOccluderCell {
	float farthest;
	float nearest;
	// depth steps between neighbor pixels, all equal on a plane
	float2 lowest;
	float2 highest;
};

void ShalltearAddOccluderPixels(inout ShalltearOccluderCell cell, float4 depths) {
	cell.farthest = min(cell.farthest, min(min(depths.x, depths.y), min(depths.z, depths.w)));
	cell.nearest = max(cell.nearest, max(max(depths.x, depths.y), max(depths.z, depths.w)));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	const uint2 size = uint2(gCells.width, gCells.height);
	const uint2 cells = (size + gCells.cell - 1u) / gCells.cell;
	if (id.x >= cells.x || id.y >= cells.y) {
		return;
	}
	const uint2 first = id.xy * gCells.cell;
	const uint2 last = min(first + gCells.cell, size);
	ShalltearOccluderCell cell;
	cell.farthest = 1.0;
	cell.nearest = 0.0;
	cell.lowest = float2(1.0, 1.0);
	cell.highest = float2(-1.0, -1.0);
	for (uint y = first.y; y < last.y; ++y) {
		// each pixel pair is in 1 gather of the checkerboard
		for (uint x = first.x + ((first.x + y) & 1u); x < last.x; x += 2u) {
			const bool2 inside = uint2(x, y) + 1u < size;
			// w = pixel, z = right, x = below, y = right + below
			const float4 depths = gDepth.Gather(gDepthSampler, (float2(x, y) + 1.0) / float2(size));
			const bool2 own = uint2(x, y) + 1u < last;
			const float right = own.x ? depths.z : depths.w;
			const float below = own.y ? depths.x : depths.w;
			ShalltearAddOccluderPixels(cell, float4(depths.w, right, below, own.x && own.y ? depths.y : depths.w));
			if (inside.x) {
				const float2 across = float2(depths.z - depths.w, inside.y ? depths.y - depths.x : depths.z - depths.w);
				cell.lowest.x = min(cell.lowest.x, min(across.x, across.y));
				cell.highest.x = max(cell.highest.x, max(across.x, across.y));
			}
			if (inside.y) {
				const float2 down = float2(depths.x - depths.w, inside.x ? depths.y - depths.z : depths.x - depths.w);
				cell.lowest.y = min(cell.lowest.y, min(down.x, down.y));
				cell.highest.y = max(cell.highest.y, max(down.x, down.y));
			}
		}
	}
	const float2 spread = max(cell.highest - cell.lowest, 0.0);
	const uint offset = SHALLTEAR_OCCLUDER_HEADER_BYTES + (id.y * cells.x + id.x) * 12u;
	gResult.Store3(offset, uint3(asuint(cell.farthest), asuint(cell.nearest), asuint(max(spread.x, spread.y))));
	if (id.x == 0u && id.y == 0u) {
		gResult.Store(0u, gCells.stamp);
	}
}
