// shared contract between UI.hlsl and UISimple.hlsl

#ifndef SHALLTEAR_UI_COMMON_HLSLI
#define SHALLTEAR_UI_COMMON_HLSLI

#include "Color.hlsli"
#include "ShalltearAddress.hlsli"

struct UIQuad {
	float4 rect;
	float4 uv;
	float4 color0;	 // SRGB, straight alpha
	float4 color1;
	float4 radii;
	float4 clipRect;
	float4 clipRadii;
	float softness;
	uint flags;
	float rotation; // rads clockwise about center (FLAG_ROTATED)
	float pad0;
};
#define UI_QUAD_STRIDE 128

#define UI_FLAG_GLYPH 1u
#define UI_FLAG_DITHER 2u
#define UI_FLAG_GRADIENT_VERTICAL 4u
#define UI_FLAG_SDF_FROM_UV 8u
#define UI_FLAG_PREMULTIPLIED 16u
#define UI_FLAG_RING 32u
#define UI_FLAG_ROTATED 64u
#define UI_FLAG_RADIAL_FILL 128u
#define UI_FLAG_SUBPIXEL 256u

#define UI_SUBPIXEL_MARGIN_PX 1.0

#define UI_TEXTURE_DECODES 1u

#define UI_PASS_COLOR 0u
#define UI_PASS_COVERAGE 1u
#define UI_PASS_BLUR_X 2u
#define UI_PASS_BLUR_Y 3u
#define UI_PASS_RING_HOLLOW 4u

struct UIPush {
	float2 viewportSize;
	float2 originPx;
	ShalltearAddress quadAddress;
	uint textureFlags;
	uint passMode;
};
SHALLTEAR_PUSH_BLOCK(UIPush, gPush)

[[vk::binding(1, 1)]] Texture2D sltUITexture;
[[vk::binding(2, 1)]] SamplerState sltUISampler;

#endif
