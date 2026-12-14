#ifndef SHALLTEAR_TERRAIN_LAYERS_HLSLI
#define SHALLTEAR_TERRAIN_LAYERS_HLSLI

#include "Surface.hlsli"
#include "Terrain/TerrainData.hlsli"

#define TERRAIN_LAYER_TRIPLANAR 1u
#define TERRAIN_MIN_WEIGHT 0.02

// material's look, used where an entry has no layer texture
struct TerrainPlain {
	float3 color;
	float smoothness;
};

// per world axis: camera-relative position * scale + phase
struct TerrainLayerPlace {
	float3 uv;
	float3 dx;
	float3 dy;
	float3 blend;
};

struct TerrainPlaneUV {
	float2 uv;
	float2 dx;
	float2 dy;
};

struct TerrainLayerSample {
	float3 color;
	// world space, unnormalized
	float3 normal;
	float4 mask;
};

TerrainLayer TerrainLoadLayer(uint slot) {
	return SHALLTEAR_LOAD(TerrainLayer, ShalltearAddressAdd(gTerrain.layers, slot * 80u), 16);
}

TerrainLayerPlace TerrainPlaceLayer(TerrainLayer layer, float3 positionRWS, float3 positionDdx, float3 positionDdy, float3 normalWS) {
	float3 scale = float3(layer.tiling.x, layer.tiling.y, layer.tiling.y);
	TerrainLayerPlace place;
	place.uv = positionRWS * scale + float3(layer.tiling.z, layer.vertical.x, layer.tiling.w);
	place.dx = positionDdx * scale;
	place.dy = positionDdy * scale;
	place.blend = float3(0.0, 1.0, 0.0);
	if ((uint(layer.surface.w) & TERRAIN_LAYER_TRIPLANAR) != 0u) {
		float3 blend = pow(abs(normalWS), float3(4.0, 4.0, 4.0));
		place.blend = blend / (blend.x + blend.y + blend.z);
	}
	return place;
}

// u along tangent, v along -bitangent, each plane right-handed
TerrainPlaneUV TerrainPlane(TerrainLayerPlace place, uint axis, float side) {
	TerrainPlaneUV plane;
	if (axis == 1u) {
		plane.uv = place.uv.xz;
		plane.dx = place.dx.xz;
		plane.dy = place.dy.xz;
	} else if (axis == 0u) {
		plane.uv = float2(-side * place.uv.z, -place.uv.y);
		plane.dx = float2(-side * place.dx.z, -place.dx.y);
		plane.dy = float2(-side * place.dy.z, -place.dy.y);
	} else {
		plane.uv = float2(side * place.uv.x, -place.uv.y);
		plane.dx = float2(side * place.dx.x, -place.dx.y);
		plane.dy = float2(side * place.dy.x, -place.dy.y);
	}
	return plane;
}

float4 TerrainSampleLayerTexture(Texture2DArray<float4> layers, SamplerState layerSampler, uint slot, TerrainPlaneUV plane) {
	return layers.SampleGrad(layerSampler, float3(plane.uv, float(slot)), plane.dx, plane.dy);
}

float3 TerrainPlaneNormal(float4 texel, float scale, float3 tangent, float3 bitangent, float3 face, float3 normalWS) {
	float3 tangentNormal = ShalltearUnpackNormalMap(texel, scale);
	float3 surface = float3(dot(normalWS, tangent), dot(normalWS, bitangent), dot(normalWS, face));
	float3 blended = float3(tangentNormal.xy + surface.xy, abs(tangentNormal.z) * surface.z);
	return blended.x * tangent + blended.y * bitangent + blended.z * face;
}

void TerrainSamplePlane(TerrainLayer layer, uint slot, TerrainLayerPlace place, float3 normalWS, uint axis, float weight, inout TerrainLayerSample result) {
	float side = normalWS[axis] < 0.0 ? -1.0 : 1.0;
	TerrainPlaneUV plane = TerrainPlane(place, axis, side);
	float3 tangent = axis == 1u ? float3(1.0, 0.0, 0.0) : (axis == 0u ? float3(0.0, 0.0, -side) : float3(side, 0.0, 0.0));
	float3 bitangent = axis == 1u ? float3(0.0, 0.0, -1.0) : float3(0.0, 1.0, 0.0);
	float3 face = axis == 1u ? float3(0.0, 1.0, 0.0) : (axis == 0u ? float3(side, 0.0, 0.0) : float3(0.0, 0.0, side));
	result.color += TerrainSampleLayerTexture(layerColors, layerColorsSampler, slot, plane).rgb * weight;
	float4 texel = TerrainSampleLayerTexture(layerNormals, layerNormalsSampler, slot, plane);
	result.normal += TerrainPlaneNormal(texel, layer.tint.a, tangent, bitangent, face, normalWS) * weight;
	result.mask += TerrainSampleLayerTexture(layerMasks, layerMasksSampler, slot, plane) * weight;
}

TerrainLayerSample TerrainSampleLayer(TerrainLayer layer, uint slot, TerrainLayerPlace place, float3 normalWS) {
	TerrainLayerSample result;
	result.color = float3(0.0, 0.0, 0.0);
	result.normal = float3(0.0, 0.0, 0.0);
	result.mask = float4(0.0, 0.0, 0.0, 0.0);
	TerrainSamplePlane(layer, slot, place, normalWS, 1u, place.blend.y, result);
	if (place.blend.y < 1.0) {
		if (place.blend.x > 0.0) {
			TerrainSamplePlane(layer, slot, place, normalWS, 0u, place.blend.x, result);
		}
		if (place.blend.z > 0.0) {
			TerrainSamplePlane(layer, slot, place, normalWS, 2u, place.blend.z, result);
		}
	}
	result.color *= layer.tint.rgb;
	return result;
}

float TerrainSampleLayerHeight(TerrainLayer layer, uint slot, TerrainLayerPlace place, float3 normalWS) {
	float height = TerrainSampleLayerTexture(layerMasks, layerMasksSampler, slot, TerrainPlane(place, 1u, 1.0)).b * place.blend.y;
	if (place.blend.y < 1.0) {
		height += TerrainSampleLayerTexture(layerMasks, layerMasksSampler, slot, TerrainPlane(place, 0u, normalWS.x < 0.0 ? -1.0 : 1.0)).b * place.blend.x;
		height += TerrainSampleLayerTexture(layerMasks, layerMasksSampler, slot, TerrainPlane(place, 2u, normalWS.z < 0.0 ? -1.0 : 1.0)).b * place.blend.z;
	}
	return height;
}

// gradients from uniform control flow
void TerrainShadeLayers(TerrainWeights weights, TerrainPlain plain, float3 positionRWS, float3 positionDdx, float3 positionDdy, float3 normalWS,
						inout ShalltearSurface surface, out float3 shadedNormalWS) {
	float scale = 1.0 / max(weights.coverage, 1e-4);
	float distance = length(positionRWS - gTerrain.viewpointRWS);
	float near = gTerrain.layerDistance > 0.0 ? saturate((1.0 - distance / gTerrain.layerDistance) * 5.0) : 0.0;
	bool transition = near > 0.0 && gTerrain.heightTransition > 0.0;

	float3 farColor = float3(0.0, 0.0, 0.0);
	float farSmoothness = 0.0;
	float farTotal = 0.0;
	float lifted[TERRAIN_ENTRIES];
	float highest = 0.0;
	[unroll] for (uint entry = 0u; entry < TERRAIN_ENTRIES; ++entry) {
		float weight = weights.weight[entry] * scale;
		lifted[entry] = weight;
		if (weight < TERRAIN_MIN_WEIGHT) {
			continue;
		}
		uint slot = weights.slot[entry];
		if (slot == TERRAIN_NO_LAYER) {
			farColor += plain.color * weight;
			farSmoothness += plain.smoothness * weight;
			lifted[entry] += transition ? 0.5 : 0.0;
		} else {
			TerrainLayer layer = TerrainLoadLayer(slot);
			farColor += layer.average.rgb * layer.tint.rgb * weight;
			farSmoothness += layer.average.a * layer.surface.y * weight;
			if (transition) {
				TerrainLayerPlace place = TerrainPlaceLayer(layer, positionRWS, positionDdx, positionDdy, normalWS);
				lifted[entry] += TerrainSampleLayerHeight(layer, slot, place, normalWS) + layer.surface.z;
			}
		}
		farTotal += weight;
		highest = max(highest, lifted[entry]);
	}

	float farScale = 1.0 / max(farTotal, 1e-4);
	surface.baseColor = farColor * farScale;
	surface.roughness = 1.0 - farSmoothness * farScale;
	surface.metallic = 0.0;
	surface.occlusion = 1.0;
	shadedNormalWS = normalWS;
	if (near <= 0.0) {
		return;
	}

	float3 color = float3(0.0, 0.0, 0.0);
	float3 normal = float3(0.0, 0.0, 0.0);
	float4 mask = float4(0.0, 0.0, 0.0, 0.0);
	float total = 0.0;
	[unroll] for (uint shown = 0u; shown < TERRAIN_ENTRIES; ++shown) {
		if (weights.weight[shown] * scale < TERRAIN_MIN_WEIGHT) {
			continue;
		}
		float share = transition ? max(lifted[shown] - (highest - gTerrain.heightTransition), 0.0) : lifted[shown];
		if (share <= 0.0) {
			continue;
		}
		uint slot = weights.slot[shown];
		if (slot == TERRAIN_NO_LAYER) {
			color += plain.color * share;
			normal += normalWS * share;
			mask += float4(0.0, 1.0, 0.5, plain.smoothness) * share;
		} else {
			TerrainLayer layer = TerrainLoadLayer(slot);
			TerrainLayerSample sample = TerrainSampleLayer(layer, slot, TerrainPlaceLayer(layer, positionRWS, positionDdx, positionDdy, normalWS), normalWS);
			color += sample.color * share;
			normal += sample.normal * share;
			mask += float4(sample.mask.r * layer.surface.x, sample.mask.g, sample.mask.b, sample.mask.a * layer.surface.y) * share;
		}
		total += share;
	}
	if (total > 0.0) {
		float inverse = 1.0 / total;
		surface.baseColor = lerp(surface.baseColor, color * inverse, near);
		surface.metallic = mask.r * inverse * near;
		surface.occlusion = lerp(1.0, mask.g * inverse, near);
		surface.roughness = lerp(surface.roughness, 1.0 - mask.a * inverse, near);
		shadedNormalWS = normalize(lerp(normalWS, normal * inverse, near));
	}
}

#endif
