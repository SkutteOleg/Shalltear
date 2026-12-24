#pragma shalltear_blend opaque
#pragma shalltear_depth off
#pragma shalltear_cull off

#include "Color.hlsli"
#include "ShalltearAddress.hlsli"

[[vk::binding(0, 2)]] Texture2D sltSceneColor;
[[vk::binding(1, 2)]] SamplerState sltSceneSampler;
[[vk::binding(2, 2)]] Texture2D sltPassInput0;
[[vk::binding(3, 2)]] Texture2D sltPassInput1;

// must match PostProcessPush in PostProcessPass.cpp
struct ShalltearPostProcessPush {
	float4 vignetteColorAndIntensity;
	float4 vignetteCenterSmoothnessRounded;
	// xy is step's extent in pixels
	float4 extentAndStep;
	float4 bloomTintAndIntensity;
	float4 bloomParams;
	ShalltearAddress gradeAddress;
};

SHALLTEAR_PUSH_BLOCK(ShalltearPostProcessPush, gPost)

// must match PostProcessGrade in PostProcessPass.cpp
struct ShalltearPostGrade {
	float4 colorFilterAndContrast;
	// x is hue shift in rads, z is 2^stops
	float4 hueSaturationExposure;
	float4 whiteBalance0;
	float4 whiteBalance1;
	float4 whiteBalance2;
	float4 shadows;
	float4 midtones;
	float4 highlights;
	float4 limits;
	uint4 flags;
};

#define SHALLTEAR_POST_STEP_PREFILTER 0
#define SHALLTEAR_POST_STEP_DOWNSAMPLE 1
#define SHALLTEAR_POST_STEP_UPSAMPLE 2
#define SHALLTEAR_POST_STEP_COMPOSITE 3
#define SHALLTEAR_POST_STEP_PREFILTER_BILINEAR 4
#define SHALLTEAR_POST_STEP_BLUR_HORIZONTAL 5
#define SHALLTEAR_POST_STEP_BLUR_VERTICAL 6
#define SHALLTEAR_POST_STEP_UPSAMPLE_BILINEAR 7
#define SHALLTEAR_POST_STEP_COMPOSITE_BILINEAR 8

#define SHALLTEAR_POST_CONTRAST_PIVOT 0.18

static const float3 SHALLTEAR_POST_LUMA = float3(0.2126, 0.7152, 0.0722);

struct VSOutput {
	float4 positionCS : SV_Position;
	float2 uv : TEXCOORD0;
};

VSOutput VSMain(uint vertexId : SV_VertexID) {
	VSOutput output;
	float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
	output.positionCS = float4(corner * 2.0 - 1.0, 0.0, 1.0);
	output.uv = float2(corner.x, 1.0 - corner.y);
	return output;
}

float3 ShalltearPostHueShift(float3 color, float radians) {
	float c = cos(radians);
	float s = sin(radians);
	float3x3 m = float3x3(
		0.299 + 0.701 * c + 0.168 * s, 0.587 - 0.587 * c + 0.330 * s, 0.114 - 0.114 * c - 0.497 * s,
		0.299 - 0.299 * c - 0.328 * s, 0.587 + 0.413 * c + 0.035 * s, 0.114 - 0.114 * c + 0.292 * s,
		0.299 - 0.300 * c + 1.250 * s, 0.587 - 0.588 * c - 1.050 * s, 0.114 + 0.886 * c - 0.203 * s);
	return mul(m, color);
}

float ShalltearPostRamp(float edge0, float edge1, float x) {
	float t = saturate((x - edge0) / (edge1 - edge0));
	return t * t * (3.0 - 2.0 * t);
}

float3 ShalltearPostGradeColor(float3 color, ShalltearPostGrade grade) {
	if (grade.flags.x != 0u) {
		color *= grade.hueSaturationExposure.z;
	}
	if (grade.flags.y != 0u) {
		color = float3(dot(grade.whiteBalance0.rgb, color), dot(grade.whiteBalance1.rgb, color), dot(grade.whiteBalance2.rgb, color));
	}
	if (grade.flags.x != 0u) {
		color = (color - SHALLTEAR_POST_CONTRAST_PIVOT) * grade.colorFilterAndContrast.w + SHALLTEAR_POST_CONTRAST_PIVOT;
		color *= grade.colorFilterAndContrast.rgb;
	}
	if (grade.flags.z != 0u) {
		float luma = dot(color, SHALLTEAR_POST_LUMA);
		float shadows = 1.0 - ShalltearPostRamp(grade.limits.x, grade.limits.y, luma);
		float highlights = ShalltearPostRamp(grade.limits.z, grade.limits.w, luma);
		color *= grade.shadows.rgb * shadows + grade.midtones.rgb * (1.0 - shadows - highlights) + grade.highlights.rgb * highlights;
	}
	if (grade.flags.x != 0u) {
		if (abs(grade.hueSaturationExposure.x) > 1e-6) {
			color = ShalltearPostHueShift(color, grade.hueSaturationExposure.x);
		}
		float luma = dot(color, SHALLTEAR_POST_LUMA);
		color = luma + (color - luma) * grade.hueSaturationExposure.y;
	}
	return max(color, 0.0);
}

float2 ShalltearBloomTargetTexel() {
	return 1.0 / max(gPost.extentAndStep.xy, 1.0);
}

float2 ShalltearBloomSourceTexel(uint step) {
	float2 texel = ShalltearBloomTargetTexel();
	return step == SHALLTEAR_POST_STEP_UPSAMPLE || step == SHALLTEAR_POST_STEP_COMPOSITE
			   ? texel * 2.0
			   : texel * 0.5;
}

float3 ShalltearBloomEncode(float3 color) {
	return gShalltearGammaColorSpace ? sqrt(color) : color;
}

float3 ShalltearBloomTap(Texture2D source, float2 uv, bool level) {
	float3 stored = source.Sample(sltSceneSampler, uv).rgb;
	return level && gShalltearGammaColorSpace ? stored * stored : stored;
}

float3 ShalltearBloomDownsample(Texture2D source, float2 uv, float2 texel, bool level) {
	float3 a = ShalltearBloomTap(source, uv + texel * float2(-2.0, -2.0), level);
	float3 b = ShalltearBloomTap(source, uv + texel * float2(0.0, -2.0), level);
	float3 c = ShalltearBloomTap(source, uv + texel * float2(2.0, -2.0), level);
	float3 d = ShalltearBloomTap(source, uv + texel * float2(-1.0, -1.0), level);
	float3 e = ShalltearBloomTap(source, uv + texel * float2(1.0, -1.0), level);
	float3 f = ShalltearBloomTap(source, uv + texel * float2(-2.0, 0.0), level);
	float3 g = ShalltearBloomTap(source, uv, level);
	float3 h = ShalltearBloomTap(source, uv + texel * float2(2.0, 0.0), level);
	float3 i = ShalltearBloomTap(source, uv + texel * float2(-1.0, 1.0), level);
	float3 j = ShalltearBloomTap(source, uv + texel * float2(1.0, 1.0), level);
	float3 k = ShalltearBloomTap(source, uv + texel * float2(-2.0, 2.0), level);
	float3 l = ShalltearBloomTap(source, uv + texel * float2(0.0, 2.0), level);
	float3 m = ShalltearBloomTap(source, uv + texel * float2(2.0, 2.0), level);
	float3 result = (d + e + i + j) * 0.125;
	result += (a + b + g + f) * 0.03125;
	result += (b + c + h + g) * 0.03125;
	result += (f + g + l + k) * 0.03125;
	result += (g + h + m + l) * 0.03125;
	return result;
}

// exact 4-tap bilinear factorization of the 9-tap [1 2 1; 2 4 2; 1 2 1]/16 tent filter at arbitrary uv
float3 ShalltearBloomUpsample(Texture2D source, float2 uv, float2 texel) {
	if (!gShalltearGammaColorSpace) {
		uint srcWidth, srcHeight;
		source.GetDimensions(srcWidth, srcHeight);
		float2 srcSize = max(float2(srcWidth, srcHeight), 1.0);
		float2 srcTexel = 1.0 / srcSize;
		float2 pos = uv * srcSize - 0.5;
		float2 base = floor(pos);
		float2 t = pos - base;
		float2 w0 = 3.0 - 2.0 * t;
		float2 w1 = 1.0 + 2.0 * t;
		float2 uv0 = (base + 0.5 - (1.0 - t) / w0) * srcTexel;
		float2 uv1 = (base + 1.5 + t / w1) * srcTexel;
		float2 weight0 = w0 * 0.25;
		float2 weight1 = w1 * 0.25;
		float3 row0 = source.Sample(sltSceneSampler, float2(uv0.x, uv0.y)).rgb * weight0.x +
					  source.Sample(sltSceneSampler, float2(uv1.x, uv0.y)).rgb * weight1.x;
		float3 row1 = source.Sample(sltSceneSampler, float2(uv0.x, uv1.y)).rgb * weight0.x +
					  source.Sample(sltSceneSampler, float2(uv1.x, uv1.y)).rgb * weight1.x;
		return row0 * weight0.y + row1 * weight1.y;
	}
	float3 result = ShalltearBloomTap(source, uv + texel * float2(-1.0, -1.0), true);
	result += ShalltearBloomTap(source, uv + texel * float2(0.0, -1.0), true) * 2.0;
	result += ShalltearBloomTap(source, uv + texel * float2(1.0, -1.0), true);
	result += ShalltearBloomTap(source, uv + texel * float2(-1.0, 0.0), true) * 2.0;
	result += ShalltearBloomTap(source, uv, true) * 4.0;
	result += ShalltearBloomTap(source, uv + texel * float2(1.0, 0.0), true) * 2.0;
	result += ShalltearBloomTap(source, uv + texel * float2(-1.0, 1.0), true);
	result += ShalltearBloomTap(source, uv + texel * float2(0.0, 1.0), true) * 2.0;
	result += ShalltearBloomTap(source, uv + texel * float2(1.0, 1.0), true);
	return result * 0.0625;
}

static const float SHALLTEAR_BLOOM_GAUSSIAN[5] = {924.0 / 4070.0, 792.0 / 4070.0, 495.0 / 4070.0, 220.0 / 4070.0, 66.0 / 4070.0};

// texel is target's, source twice as large
float3 ShalltearBloomBlurHorizontal(float2 uv, float2 texel) {
	float3 result = ShalltearBloomTap(sltPassInput0, uv, true) * SHALLTEAR_BLOOM_GAUSSIAN[0];
	[unroll] for (uint tap = 1; tap < 5; ++tap) {
		float2 offset = float2(texel.x * (float)tap, 0.0);
		result += (ShalltearBloomTap(sltPassInput0, uv - offset, true) + ShalltearBloomTap(sltPassInput0, uv + offset, true)) * SHALLTEAR_BLOOM_GAUSSIAN[tap];
	}
	return result;
}

float3 ShalltearBloomBlurVertical(float2 uv, float2 texel) {
	float nearWeight = SHALLTEAR_BLOOM_GAUSSIAN[1] + SHALLTEAR_BLOOM_GAUSSIAN[2];
	float farWeight = SHALLTEAR_BLOOM_GAUSSIAN[3] + SHALLTEAR_BLOOM_GAUSSIAN[4];
	float2 nearOffset = float2(0.0, texel.y * (SHALLTEAR_BLOOM_GAUSSIAN[1] + 2.0 * SHALLTEAR_BLOOM_GAUSSIAN[2]) / nearWeight);
	float2 farOffset = float2(0.0, texel.y * (3.0 * SHALLTEAR_BLOOM_GAUSSIAN[3] + 4.0 * SHALLTEAR_BLOOM_GAUSSIAN[4]) / farWeight);
	float3 result = ShalltearBloomTap(sltPassInput0, uv, true) * SHALLTEAR_BLOOM_GAUSSIAN[0];
	result += (ShalltearBloomTap(sltPassInput0, uv - nearOffset, true) + ShalltearBloomTap(sltPassInput0, uv + nearOffset, true)) * nearWeight;
	result += (ShalltearBloomTap(sltPassInput0, uv - farOffset, true) + ShalltearBloomTap(sltPassInput0, uv + farOffset, true)) * farWeight;
	return result;
}

float3 ShalltearBloomThreshold(float3 color) {
	float threshold = gPost.bloomParams.x;
	float knee = gPost.bloomParams.y;
	// knee should not amplify a firefly; ordered > 0 maps NaN to 0 even when optimized
	color = select(color > 0.0, min(color, gPost.bloomParams.w), 0.0);
	float brightness = max(color.r, max(color.g, color.b));
	float soft = brightness - threshold + knee;
	soft = clamp(soft, 0.0, 2.0 * knee);
	soft = soft * soft / (4.0 * knee + 1e-4);
	float contribution = max(soft, brightness - threshold) / max(brightness, 1e-4);
	return color * contribution;
}

float4 PSMain(VSOutput input) : SV_Target {
	uint step = (uint)(gPost.extentAndStep.z + 0.5);
	float2 sourceTexel = ShalltearBloomSourceTexel(step);

	// steps shall return before grading runs
	if (step == SHALLTEAR_POST_STEP_PREFILTER) {
		float3 bright = ShalltearBloomThreshold(ShalltearBloomDownsample(sltSceneColor, input.uv, sourceTexel, false));
		return float4(ShalltearBloomEncode(bright), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_DOWNSAMPLE) {
		return float4(ShalltearBloomEncode(ShalltearBloomDownsample(sltPassInput0, input.uv, sourceTexel, true)), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_UPSAMPLE) {
		float3 lower = ShalltearBloomUpsample(sltPassInput0, input.uv, sourceTexel);
		float3 here = ShalltearBloomTap(sltPassInput1, input.uv, true);
		return float4(ShalltearBloomEncode(lerp(here, lower, gPost.bloomParams.z)), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_PREFILTER_BILINEAR) {
		float3 bright = ShalltearBloomThreshold(ShalltearBloomTap(sltSceneColor, input.uv, false));
		return float4(ShalltearBloomEncode(bright), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_BLUR_HORIZONTAL) {
		return float4(ShalltearBloomEncode(ShalltearBloomBlurHorizontal(input.uv, ShalltearBloomTargetTexel())), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_BLUR_VERTICAL) {
		return float4(ShalltearBloomEncode(ShalltearBloomBlurVertical(input.uv, ShalltearBloomTargetTexel())), 1.0);
	}
	if (step == SHALLTEAR_POST_STEP_UPSAMPLE_BILINEAR) {
		float3 lower = ShalltearBloomTap(sltPassInput0, input.uv, true);
		float3 here = ShalltearBloomTap(sltPassInput1, input.uv, true);
		return float4(ShalltearBloomEncode(lerp(here, lower, gPost.bloomParams.z)), 1.0);
	}

	float3 color = sltSceneColor.Sample(sltSceneSampler, input.uv).rgb;

	bool decoded = gShalltearGammaColorSpace &&
				   (gPost.bloomTintAndIntensity.w > 0.0 || gPost.extentAndStep.w > 0.5 || !ShalltearAddressIsNull(gPost.gradeAddress));
	if (decoded) {
		color = ShalltearSrgbToLinearUnclamped(color);
	}

	// bloom added before grade (filters should tint it too)
	if (gPost.bloomTintAndIntensity.w > 0.0) {
		float3 bloom;
		[branch] if (step == SHALLTEAR_POST_STEP_COMPOSITE_BILINEAR) {
			bloom = ShalltearBloomTap(sltPassInput0, input.uv, true);
		} else {
			bloom = ShalltearBloomUpsample(sltPassInput0, input.uv, sourceTexel);
		}
		color += bloom * gPost.bloomTintAndIntensity.rgb * gPost.bloomTintAndIntensity.w;
	}

	if (gPost.extentAndStep.w > 0.5) {
		float2 d = abs(input.uv - gPost.vignetteCenterSmoothnessRounded.xy) * gPost.vignetteColorAndIntensity.w;
		float aspect = gPost.extentAndStep.y > 0.0 ? gPost.extentAndStep.x / gPost.extentAndStep.y : 1.0;
		d.x *= lerp(1.0, aspect, gPost.vignetteCenterSmoothnessRounded.w);
		float factor = pow(saturate(1.0 - dot(d, d)), gPost.vignetteCenterSmoothnessRounded.z);
		color *= lerp(gPost.vignetteColorAndIntensity.rgb, 1.0, factor);
	}

	if (!ShalltearAddressIsNull(gPost.gradeAddress)) {
		// after bloom, before curve
		color = ShalltearPostGradeColor(color, SHALLTEAR_LOAD(ShalltearPostGrade, gPost.gradeAddress, 16));
	}

	return float4(decoded ? ShalltearLinearToSrgbUnclamped(color) : color, 1.0);
}
