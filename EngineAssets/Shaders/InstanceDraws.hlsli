#ifndef SHALLTEAR_INSTANCE_DRAWS_HLSLI
#define SHALLTEAR_INSTANCE_DRAWS_HLSLI

// kernels can't bind the damn view block of ShalltearCommon.hlsli
#include "ShalltearAddress.hlsli"

// must match SHALLTEAR_PER_DRAW_STRIDE
#define SHALLTEAR_INSTANCE_DRAW_STRIDE 128

// must match InstanceDrawInfo in ProceduralRenderer.h
struct ShalltearInstanceDrawInfo {
	ShalltearAddress vertexAddress;
	float alphaClipThreshold;
	uint flags;
};

struct ShalltearInstance {
	// world matrix columns
	float3 axisX;
	float3 axisY;
	float3 axisZ;
	float3 positionWS;
	float4 color;
};

// must match ShalltearPerDraw in ShalltearCommon.hlsli
void ShalltearStoreInstanceDraw(ShalltearAddress draws, uint index, ShalltearInstance instance, ShalltearInstanceDrawInfo info) {
	ShalltearAddress at = ShalltearAddressAdd(draws, ShalltearAddressOffset(index) * SHALLTEAR_INSTANCE_DRAW_STRIDE);
	float3 normalX = cross(instance.axisY, instance.axisZ);
	float3 normalY = cross(instance.axisZ, instance.axisX);
	float3 normalZ = cross(instance.axisX, instance.axisY);
	float determinant = dot(instance.axisX, normalX);
	float inverse = abs(determinant) > 1e-30 ? 1.0 / determinant : 0.0;
	// must match ShalltearInstanceColor
	uint4 tint = f32tof16(1.0 - instance.color);
	SHALLTEAR_STORE(float4, at, float4(instance.axisX, 0.0), 16);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(at, 16), float4(instance.axisY, 0.0), 16);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(at, 32), float4(instance.axisZ, 0.0), 16);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(at, 48), float4(instance.positionWS, 1.0), 16);
	SHALLTEAR_STORE(uint4, ShalltearAddressAdd(at, 64), uint4(asuint(normalX * inverse), tint.x | (tint.y << 16)), 16);
	SHALLTEAR_STORE(uint4, ShalltearAddressAdd(at, 80), uint4(asuint(normalY * inverse), tint.z | (tint.w << 16)), 16);
	SHALLTEAR_STORE(float4, ShalltearAddressAdd(at, 96), float4(normalZ * inverse, 0.0), 16);
	SHALLTEAR_STORE(ShalltearAddress, ShalltearAddressAdd(at, 112), info.vertexAddress, 8);
	SHALLTEAR_STORE(uint2, ShalltearAddressAdd(at, 120), uint2(asuint(info.alphaClipThreshold), info.flags), 8);
}

#endif
