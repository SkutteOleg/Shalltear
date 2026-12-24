#pragma once

#include "Shalltear/Core/Graphics/RenderPass.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/PostProcessing/PostProcessProfile.h"
#include "Shalltear/PostProcessing/PostProcessingAPI.h"

namespace Shalltear::PostProcessOps {

	// must match SHALLTEAR_POST_STEP_* in PostProcess.hlsl
	enum class BloomStep : u32 {
		Prefilter = 0,
		Downsample = 1,
		Upsample = 2,
		Composite = 3,
		PrefilterBilinear = 4,
		BlurHorizontal = 5,
		BlurVertical = 6,
		UpsampleBilinear = 7,
		CompositeBilinear = 8
	};

	inline constexpr i32 MAX_BLOOM_LEVELS = 10;

	SHALLTEAR_POSTPROCESSING_API i32 BloomLevelCount(Vec2I extent, i32 maxIterations, i32 skipIterations);

	SHALLTEAR_POSTPROCESSING_API void DeclareBloomPlan(PassPlan& plan, BloomFilter filter, i32 levels);

	// stepCount should match a plan made by DeclareBloomPlan
	SHALLTEAR_POSTPROCESSING_API BloomStep BloomStepAt(BloomFilter filter, u32 step, u32 stepCount);

	inline bool IsCompositeStep(BloomStep step) { return step == BloomStep::Composite || step == BloomStep::CompositeBilinear; }

} // namespace Shalltear::PostProcessOps
