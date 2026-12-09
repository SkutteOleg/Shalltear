// integer-aligned unrounded non-ring UI quads, clipped in vertex shader with no discard

#pragma shalltear_blend alpha
#pragma shalltear_depth off
#pragma shalltear_cull off

#include "UICommon.hlsli"

struct VSOutput {
	float4 positionCS : SV_Position;
	float2 uv : TEXCOORD0;
	float4 color : COLOR0;
	nointerpolation uint flags : TEXCOORD1;
};

VSOutput VSMain(uint vertexId : SV_VertexID) {
	uint quadIndex = vertexId / 6u;
	uint cornerIndex = vertexId - quadIndex * 6u;

	UIQuad quad = SHALLTEAR_LOAD(UIQuad, ShalltearAddressAdd(gPush.quadAddress, ShalltearAddressOffset(quadIndex) * UI_QUAD_STRIDE), 4);

	float2 clippedMin = max(quad.rect.xy, quad.clipRect.xy);
	float2 clippedMax = min(quad.rect.xy + quad.rect.zw, quad.clipRect.xy + quad.clipRect.zw);
	if (clippedMin.x >= clippedMax.x || clippedMin.y >= clippedMax.y) {
		VSOutput empty = (VSOutput)0;
		empty.positionCS = float4(0.0, 0.0, 0.0, 1.0);
		return empty;
	}

	float2 corner = float2(0.0, 0.0);
	if (cornerIndex == 1u) {
		corner = float2(1.0, 0.0);
	} else if (cornerIndex == 2u || cornerIndex == 4u) {
		corner = float2(1.0, 1.0);
	} else if (cornerIndex == 5u) {
		corner = float2(0.0, 1.0);
	}

	float2 positionPx = lerp(clippedMin, clippedMax, corner);
	float2 interpCorner = (positionPx - quad.rect.xy) / max(quad.rect.zw, 1e-4);

	VSOutput output;
	float2 local = positionPx - gPush.originPx;
	output.positionCS = float4(
		2.0 * local.x / gPush.viewportSize.x - 1.0,
		1.0 - 2.0 * local.y / gPush.viewportSize.y,
		0.0, 1.0);
	output.uv = quad.uv.xy + interpCorner * quad.uv.zw;
	output.color = ((quad.flags & UI_FLAG_GRADIENT_VERTICAL) != 0u)
					   ? lerp(quad.color0, quad.color1, interpCorner.y)
					   : lerp(quad.color0, quad.color1, interpCorner.x);
	output.flags = quad.flags;
	return output;
}

float4 PSMain(VSOutput input) : SV_Target {
	float4 texel = sltUITexture.Sample(sltUISampler, input.uv);
	if ((gPush.textureFlags & UI_TEXTURE_DECODES) != 0u) {
		texel.rgb = ShalltearLinearToSrgb(texel.rgb);
	}
	float4 color = input.color;
	if ((input.flags & UI_FLAG_GLYPH) != 0u) {
		color.a *= texel.r;
	} else {
		if ((input.flags & UI_FLAG_PREMULTIPLIED) != 0u && texel.a > 0.0) {
			texel.rgb /= texel.a;
		}
		color *= texel;
	}
	return color;
}
