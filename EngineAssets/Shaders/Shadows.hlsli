// only reader of the shadow map array

#ifndef SHALLTEAR_SHADOWS_HLSLI
#define SHALLTEAR_SHADOWS_HLSLI

#include "ShalltearCommon.hlsli"
#include "CascadeSelect.hlsli"

// must match ShaderReflection.h's SHADER_SHADOW_MOMENTS_CONSTANT_ID
#define SHALLTEAR_SHADOW_MOMENTS_CONSTANT 101
[[vk::constant_id(SHALLTEAR_SHADOW_MOMENTS_CONSTANT)]] const bool gShalltearShadowMoments = false;

// must match ShaderReflection.h's SHADER_SHADOW_PCF_TAPS_CONSTANT_ID
#define SHALLTEAR_SHADOW_PCF_TAPS_CONSTANT 103
[[vk::constant_id(SHALLTEAR_SHADOW_PCF_TAPS_CONSTANT)]] const uint gShalltearShadowPcfTaps = 5;

// only declared by a shader that shadows
// moments under gShalltearShadowMoments, depth otherwise
[[vk::binding(1, 0)]] Texture2D<float4> sltShadowAtlas;
[[vk::binding(2, 0)]] SamplerState sltShadowSampler;
[[vk::binding(3, 0)]] Texture2D<float4> sltPunctualShadowAtlas;

struct ShalltearShadowMap {
	float4 column0;
	float4 column1;
	float4 column2;
	float4 column3;
	float4 uvBounds;
	float farDepth;
	float worldTexelSize;
	float depthBias;
	float normalBias;
	float normalOffset;
};

ShalltearShadowMap ShalltearLoadShadowMap(uint index) {
	return SHALLTEAR_LOAD(ShalltearShadowMap,
		ShalltearAddressAdd(sltShadowMapAddress, ShalltearAddressOffset(index) * SHALLTEAR_SHADOW_MAP_STRIDE), 16);
}

// steepest receiver slope as a tangent ~84 degrees
#define SHALLTEAR_SHADOW_MAX_SLOPE 10.0

// biases in texels of this map, normalOffset in meters -> applied before projection
float3 ShalltearShadowBiasedPosition(ShalltearShadowMap map, float texelSize, float3 positionRWS,
									 float3 normalWS, float3 lightDirection) {
	float NoL = saturate(dot(normalWS, -lightDirection));
	float sinTheta = sqrt(saturate(1.0 - NoL * NoL));

	float3 offset = normalWS * ((texelSize * map.normalBias + map.normalOffset) * sinTheta);
	offset -= lightDirection * (texelSize * map.depthBias);
	return positionRWS + offset;
}

float4 ShalltearShadowProjectRaw(ShalltearShadowMap map, float3 positionRWS) {
	return map.column0 * positionRWS.x + map.column1 * positionRWS.y +
		   map.column2 * positionRWS.z + map.column3;
}

float3 ShalltearShadowProject(ShalltearShadowMap map, float3 positionRWS) {
	float4 projected = ShalltearShadowProjectRaw(map, positionRWS);
	return projected.xyz / max(projected.w, 1e-6);
}

// exact projected tangent along world delta d (avoids length/sqrt and extra matrix bias additions)
float3 ShalltearShadowProjectDelta(ShalltearShadowMap map, float3 projected, float invW, float3 delta) {
	float4 dProj = map.column0 * delta.x + map.column1 * delta.y + map.column2 * delta.z;
	return (dProj.xyz - projected * dProj.w) * invW;
}

// should stop far fetches on slanted receiver reading itself as occluder
float2 ShalltearShadowReceiverSlope(ShalltearShadowMap map, float3 projected, float invW,
									float3 positionDdx, float3 positionDdy) {
	float3 acrossX = ShalltearShadowProjectDelta(map, projected, invW, positionDdx);
	float3 acrossY = ShalltearShadowProjectDelta(map, projected, invW, positionDdy);
	float3 plane = cross(acrossX, acrossY);
	return -plane.xy * ((plane.z < 0.0 ? -1.0 : 1.0) / max(abs(plane.z), 1e-30));
}

// tent's area from its left foot to x
float ShalltearShadowTentArea(float x, float halfWidth) {
	float clamped = clamp(x, -halfWidth, halfWidth);
	return 0.5 * halfWidth * halfWidth + halfWidth * clamped - 0.5 * clamped * abs(clamped);
}

// x = where fetch lands in texels, y = weight
float2 ShalltearShadowTentFetch(uint pair, uint pairs, float offset, float halfWidth) {
	float left = float(2 * pair) - float(pairs) - offset;
	float leftArea = ShalltearShadowTentArea(left, halfWidth);
	float middleArea = ShalltearShadowTentArea(left + 1.0, halfWidth);
	float rightArea = ShalltearShadowTentArea(left + 2.0, halfWidth);
	float pairArea = max(rightArea - leftArea, 1e-6);
	return float2(float(2 * pair) - float(pairs) + 0.5 + (rightArea - middleArea) / pairArea,
				  pairArea / (halfWidth * halfWidth));
}

// texels compared with plane at their centers (not at tap), working in texel coordinates to avoid per-tap divides
float ShalltearShadowCompareTexel(Texture2D<float4> atlas, float2 tapTexel, float2 uvTexel, float reference,
								  float2 slopeTexel, float4 cellOffsets) {
	float2 shifted = tapTexel - 0.5;
	float2 lower = floor(shifted);
	float2 weight = shifted - lower;
	float2 cornerTexel = lower + 1.0;
	float4 stored = atlas.GatherRed(sltShadowSampler, cornerTexel * sltShadowAtlasTexel);
	float4 plane = (reference + dot(cornerTexel - uvTexel, slopeTexel)) + cellOffsets;
	// plane only where nearer light, reference elsewhere
	float4 lit = step(stored, max(plane, reference));
	return lerp(lerp(lit.w, lit.z, weight.x), lerp(lit.x, lit.y, weight.x), weight.y);
}

// widths 1-7 cost 1-16 bilinear fetches
float ShalltearShadowTent(Texture2D<float4> atlas, float2 uv, float reference, float2 slope, float2 reach, float4 uvBounds) {
	float invTexel = 1.0 / sltShadowAtlasTexel;
	float2 uvTexel = uv * invTexel;
	float4 uvBoundsTexel = uvBounds * invTexel;
	float2 slopeTexel = slope * sltShadowAtlasTexel;
	float2 rise = 0.5 * slopeTexel;
	float4 cellOffsets = float4(rise.y - rise.x, rise.x + rise.y, rise.x - rise.y, -rise.x - rise.y);

	uint width = min(max(gShalltearShadowPcfTaps, 1u), 7u);
	if (width <= 1) {
		return ShalltearShadowCompareTexel(atlas, clamp(uvTexel, uvBoundsTexel.xy, uvBoundsTexel.zw), uvTexel, reference, slopeTexel, cellOffsets);
	}
	float2 corner = floor(uvTexel + 0.5);
	float2 offset = uvTexel - corner;
	uint pairs = (width + 1) / 2;
	float halfWidth = 0.5 * float(width);

	float2 cols[4];
	[unroll] for (uint x = 0; x < pairs; ++x) {
		cols[x] = ShalltearShadowTentFetch(x, pairs, offset.x, halfWidth);
	}

	float sum = 0.0;
	[unroll] for (uint y = 0; y < pairs; ++y) {
		float2 row = ShalltearShadowTentFetch(y, pairs, offset.y, halfWidth);
		[unroll] for (uint x = 0; x < pairs; ++x) {
			float2 col = cols[x];
			float2 tapTexel = clamp(uvTexel + ((corner + float2(col.x, row.x)) - uvTexel) * reach, uvBoundsTexel.xy, uvBoundsTexel.zw);
			sum += col.y * row.y * ShalltearShadowCompareTexel(atlas, tapTexel, uvTexel, reference, slopeTexel, cellOffsets);
		}
	}
	return sum;
}

float ShalltearSampleBiasedShadowMap(Texture2D<float4> atlas, ShalltearShadowMap map, float texelSize, float3 biased,
									 float3 positionDdx, float3 positionDdy, float3 lightDirection, bool tileOnly = false) {
	float4 proj = ShalltearShadowProjectRaw(map, biased);
	float invW = 1.0 / max(proj.w, 1e-6);
	float3 projected = proj.xyz * invW;
	if (projected.z <= 0.0 || projected.z >= 1.0) {
		return 1.0;
	}
	if (tileOnly && (any(projected.xy < map.uvBounds.xy) || any(projected.xy > map.uvBounds.zw))) {
		return 1.0;
	}
	float2 slope = ShalltearShadowReceiverSlope(map, projected, invW, positionDdx, positionDdy);
	float towardLight = abs(ShalltearShadowProjectDelta(map, projected, invW, -lightDirection * texelSize).z);
	float2 reach = min(1.0, SHALLTEAR_SHADOW_MAX_SLOPE * towardLight / (sltShadowAtlasTexel * max(abs(slope), 1e-30)));
	return ShalltearShadowTent(atlas, projected.xy, projected.z, slope, reach, map.uvBounds);
}

float ShalltearSampleShadowMap(Texture2D<float4> atlas, ShalltearShadowMap map, float texelSize, float3 positionRWS,
							   float3 positionDdx, float3 positionDdy, float3 normalWS, float3 lightDirection, bool tileOnly = false) {
	float3 biased = ShalltearShadowBiasedPosition(map, texelSize, positionRWS, normalWS, lightDirection);
	return ShalltearSampleBiasedShadowMap(atlas, map, texelSize, biased, positionDdx, positionDdy, lightDirection, tileOnly);
}

float ShalltearMomentBound(float2 moments, float warped, float minimumVariance) {
	float variance = max(moments.y - moments.x * moments.x, minimumVariance);
	float gap = warped - moments.x;
	float bound = variance / (variance + gap * gap);
	float bleed = sltShadowMoments.z;
	return warped <= moments.x ? 1.0 : saturate((bound - bleed) / max(1.0 - bleed, 1e-4));
}

float4 ShalltearLoadMoments(float2 uv, float4 uvBounds) {
	float2 texel = clamp(uv, uvBounds.xy, uvBounds.zw) / sltShadowAtlasTexel - 0.5;
	int2 corner = int2(floor(texel));
	float2 weight = texel - float2(corner);
	// texels past bounds = stale crap (0 * NaN is NaN)
	int2 next = min(corner + 1, int2(uvBounds.zw / sltShadowAtlasTexel));
	float4 top = lerp(sltShadowAtlas.Load(int3(corner, 0)), sltShadowAtlas.Load(int3(next.x, corner.y, 0)), weight.x);
	float4 bottom = lerp(sltShadowAtlas.Load(int3(corner.x, next.y, 0)), sltShadowAtlas.Load(int3(next, 0)), weight.x);
	return lerp(top, bottom, weight.y);
}

float ShalltearSampleCascadeMoments(uint index, float3 positionRWS, float3 normalWS, float3 lightDirection) {
	ShalltearShadowMap map = ShalltearLoadShadowMap(index);
	float3 biased = ShalltearShadowBiasedPosition(map, map.worldTexelSize, positionRWS, normalWS, lightDirection);
	float3 projected = ShalltearShadowProject(map, biased);
	if (projected.z <= 0.0 || projected.z >= 1.0) {
		return 1.0;
	}
	float4 moments = ShalltearLoadMoments(projected.xy, map.uvBounds);
	// must match MomentResolve.hlsl
	float depth = 1.0 - 2.0 * projected.z;
	float2 warped = float2(exp(sltShadowMoments.x * depth), -exp(-sltShadowMoments.y * depth));
	float2 scale = 1e-4 * sltShadowMoments.xy * warped;
	return min(ShalltearMomentBound(moments.xy, warped.x, scale.x * scale.x), ShalltearMomentBound(moments.zw, warped.y, scale.y * scale.y));
}

float ShalltearSampleCascade(uint index, float3 positionRWS, float3 positionDdx, float3 positionDdy,
							 float3 normalWS, float3 lightDirection) {
	if (gShalltearShadowMoments) {
		return ShalltearSampleCascadeMoments(index, positionRWS, normalWS, lightDirection);
	}
	ShalltearShadowMap map = ShalltearLoadShadowMap(index);
	return ShalltearSampleShadowMap(sltShadowAtlas, map, map.worldTexelSize, positionRWS, positionDdx, positionDdy, normalWS, lightDirection);
}

#define SHALLTEAR_CASCADE_BLEND_FRACTION 0.1

float ShalltearObjectShadow(uint index, float3 positionRWS, float3 positionDdx, float3 positionDdy,
							float3 normalWS, float3 lightDirection) {
	float4 column = SHALLTEAR_LOAD(float4,
		ShalltearAddressAdd(ShalltearAddressAdd(sltShadowMapAddress, ShalltearAddressOffset(index) * SHALLTEAR_SHADOW_MAP_STRIDE),
							SHALLTEAR_SHADOW_MAP_COLUMN_OFFSET),
		16);
	float3 across = cross(positionRWS - column.xyz, lightDirection);
	if (dot(across, across) > column.w) {
		return 1.0;
	}
	ShalltearShadowMap map = ShalltearLoadShadowMap(index);
	return ShalltearSampleShadowMap(sltPunctualShadowAtlas, map, map.worldTexelSize, positionRWS, positionDdx, positionDdy, normalWS,
									lightDirection, true);
}

// must match shadowCount packing in RenderSystem.cpp
float ShalltearDirectionalShadow(uint firstMap, uint packed, float3 positionRWS, float3 positionDdx, float3 positionDdy,
								 float3 normalWS, float3 lightDirection, float viewDepth) {
	uint count = packed & 0xFFu;
	if (ShalltearAddressIsNull(sltShadowMapAddress) || count == 0 || viewDepth >= sltShadowFadeEnd) {
		return 1.0;
	}
	uint cascade = ShalltearCascadeIndexOf(firstMap, count, viewDepth);
	if (cascade >= count) {
		return 1.0;
	}

	float shadow = ShalltearSampleCascade(firstMap + cascade, positionRWS, positionDdx, positionDdy, normalWS, lightDirection);

	float cascadeFar = ShalltearCascadeFar(firstMap + cascade);
	float cascadeNear = cascade == 0 ? 0.0 : ShalltearCascadeFar(firstMap + cascade - 1);
	float band = (cascadeFar - cascadeNear) * SHALLTEAR_CASCADE_BLEND_FRACTION;
	if (cascade + 1 < count && band > 0.0 && viewDepth > cascadeFar - band) {
		float blend = saturate((viewDepth - (cascadeFar - band)) / band);
		shadow = lerp(shadow, ShalltearSampleCascade(firstMap + cascade + 1, positionRWS, positionDdx, positionDdy, normalWS, lightDirection), blend);
	}

	uint objectFirst = packed >> 16;
	uint objectCount = (packed >> 8) & 0xFFu;
	[loop] for (uint i = 0; i < objectCount; ++i) {
		shadow *= ShalltearObjectShadow(objectFirst + i, positionRWS, positionDdx, positionDdy, normalWS, lightDirection);
	}

	float fadeRange = max(sltShadowFadeEnd - sltShadowFadeStart, 1e-4);
	float fade = saturate((sltShadowFadeEnd - viewDepth) / fadeRange);
	return lerp(1.0, shadow, fade);
}

uint ShalltearPointFaceOf(float3 fromLight) {
	float3 a = abs(fromLight);
	if (a.x >= a.y && a.x >= a.z) {
		return fromLight.x >= 0.0 ? 0 : 1;
	}
	if (a.y >= a.z) {
		return fromLight.y >= 0.0 ? 2 : 3;
	}
	return fromLight.z >= 0.0 ? 4 : 5;
}

float ShalltearPunctualShadow(uint firstMap, uint count, float3 lightPositionRWS, float3 positionRWS,
							  float3 positionDdx, float3 positionDdy, float3 normalWS) {
	if (ShalltearAddressIsNull(sltShadowMapAddress) || count == 0) {
		return 1.0;
	}
	float3 toSurface = positionRWS - lightPositionRWS;
	float distanceToLight = max(length(toSurface), 1e-4);
	float3 fromLight = toSurface / distanceToLight;

	// scales with receiver distance
	ShalltearShadowMap map = ShalltearLoadShadowMap(firstMap);
	float texel = map.worldTexelSize * distanceToLight;
	float3 biased = ShalltearShadowBiasedPosition(map, texel, positionRWS, normalWS, fromLight);
	// faces share texel rate + bias -> face picked at biased position
	if (count > 1) {
		map = ShalltearLoadShadowMap(firstMap + min(ShalltearPointFaceOf(biased - lightPositionRWS), count - 1));
	}
	return ShalltearSampleBiasedShadowMap(sltPunctualShadowAtlas, map, texel, biased, positionDdx, positionDdy, fromLight);
}

#endif
