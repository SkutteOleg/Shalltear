#ifndef SHALLTEAR_TEXTURE_TABLE_HLSLI
#define SHALLTEAR_TEXTURE_TABLE_HLSLI

// entry = image idx in bits 0-19, sampler idx in 20-31
#define SHALLTEAR_TABLE_SAMPLER_SHIFT 20u
#define SHALLTEAR_TABLE_IMAGE_MASK 0xFFFFFu
#define SHALLTEAR_TABLE_NONE 0xFFFFFFFFu

#if SHALLTEAR_TARGET_WGSL

[[vk::binding(3, 3)]] SamplerState sltTableRepeat;
[[vk::binding(4, 3)]] SamplerState sltTableClamp;
[[vk::binding(5, 3)]] Texture2DArray<float4> sltTableColor;
[[vk::binding(6, 3)]] Texture2DArray<float4> sltTableData;
[[vk::binding(7, 3)]] TextureCubeArray<float4> sltTableCube;

// image idx = layer in bits 0-18, bit 19 set for linear array
#define SHALLTEAR_TABLE_LAYER_MASK 0x7FFFFu
#define SHALLTEAR_TABLE_DATA_BIT 0x80000u

float4 ShalltearTableSample2D(uint entry, float2 uv, float2 uvDdx, float2 uvDdy) {
	float3 at = float3(uv, float(entry & SHALLTEAR_TABLE_LAYER_MASK));
	bool clamp = (entry >> SHALLTEAR_TABLE_SAMPLER_SHIFT) != 0u;
	if ((entry & SHALLTEAR_TABLE_DATA_BIT) != 0u) {
		if (clamp) {
			return sltTableData.SampleGrad(sltTableClamp, at, uvDdx, uvDdy);
		}
		return sltTableData.SampleGrad(sltTableRepeat, at, uvDdx, uvDdy);
	}
	if (clamp) {
		return sltTableColor.SampleGrad(sltTableClamp, at, uvDdx, uvDdy);
	}
	return sltTableColor.SampleGrad(sltTableRepeat, at, uvDdx, uvDdy);
}

float4 ShalltearTableSampleCube(uint entry, float3 direction, float3 directionDdx, float3 directionDdy) {
	float4 at = float4(direction, float(entry & SHALLTEAR_TABLE_LAYER_MASK));
	if ((entry >> SHALLTEAR_TABLE_SAMPLER_SHIFT) != 0u) {
		return sltTableCube.SampleGrad(sltTableClamp, at, directionDdx, directionDdy);
	}
	return sltTableCube.SampleGrad(sltTableRepeat, at, directionDdx, directionDdy);
}

#else

[[vk::binding(0, 3)]] SamplerState sltTableSamplers[];
[[vk::binding(1, 3)]] Texture2D<float4> sltTableTextures2D[];
[[vk::binding(2, 3)]] TextureCube<float4> sltTableTexturesCube[];
[[vk::binding(3, 3)]] Texture3D<float4> sltTableTextures3D[];

float4 ShalltearTableSample2D(uint entry, float2 uv, float2 uvDdx, float2 uvDdy) {
	return sltTableTextures2D[NonUniformResourceIndex(entry & SHALLTEAR_TABLE_IMAGE_MASK)].SampleGrad(
		sltTableSamplers[NonUniformResourceIndex(entry >> SHALLTEAR_TABLE_SAMPLER_SHIFT)], uv, uvDdx, uvDdy);
}

float4 ShalltearTableSampleCube(uint entry, float3 direction, float3 directionDdx, float3 directionDdy) {
	return sltTableTexturesCube[NonUniformResourceIndex(entry & SHALLTEAR_TABLE_IMAGE_MASK)].SampleGrad(
		sltTableSamplers[NonUniformResourceIndex(entry >> SHALLTEAR_TABLE_SAMPLER_SHIFT)], direction, directionDdx, directionDdy);
}

#endif

#endif
