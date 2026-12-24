#include "PostProcessBloom.h"

#include "Shalltear/Core/Math/MathUtil.h"

#include <bit>

namespace Shalltear::PostProcessOps {

	namespace {

		constexpr RHI::Format BLOOM_FORMAT = RHI::Format::RGBA16Float;

		static_assert(2 * MAX_BLOOM_LEVELS <= static_cast<i32>(PassPlan::MAX_TARGETS), "bloom pyramid needs more targets than a plan has");
		static_assert(3 * MAX_BLOOM_LEVELS - 1 <= static_cast<i32>(PassPlan::MAX_STEPS), "bloom pyramid needs more steps than a plan has");

		u16 LevelDivisor(i32 level) { return static_cast<u16>(1 << (level + 1)); }

	} // anonymous namespace

	i32 BloomLevelCount(Vec2I extent, i32 maxIterations, i32 skipIterations) {
		const u32 longest = static_cast<u32>(Math::Max(Math::Max(extent.x, extent.y) >> 1, 1));
		const i32 octaves = static_cast<i32>(std::bit_width(longest)) - 1;
		const i32 cap = Math::Clamp(maxIterations, 1, MAX_BLOOM_LEVELS);
		return Math::Clamp(octaves - 1 - Math::Max(skipIterations, 0), 1, cap);
	}

	void DeclareBloomPlan(PassPlan& plan, BloomFilter filter, i32 levels) {
		levels = Math::Clamp(levels, 1, MAX_BLOOM_LEVELS);
		const bool gaussian = filter == BloomFilter::Gaussian;
		u8 down[MAX_BLOOM_LEVELS] = {};
		u8 up[MAX_BLOOM_LEVELS] = {};
		for (i32 level = 0; level < levels; ++level) {
			down[level] = plan.AddTarget(BLOOM_FORMAT, LevelDivisor(level));
		}
		const i32 upLevels = levels < 2 ? 0 : (gaussian ? levels : levels - 1);
		for (i32 level = 0; level < upLevels; ++level) {
			up[level] = plan.AddTarget(BLOOM_FORMAT, LevelDivisor(level));
		}

		plan.AddFullScreenStep(down[0]);
		for (i32 level = 1; level < levels; ++level) {
			if (gaussian) {
				plan.AddFullScreenStep(up[level], down[level - 1]);
				plan.AddFullScreenStep(down[level], up[level]);
			} else {
				plan.AddFullScreenStep(down[level], down[level - 1]);
			}
		}
		for (i32 level = levels - 2; level >= 0; --level) {
			const u8 lower = level == levels - 2 ? down[levels - 1] : up[level + 1];
			plan.AddFullScreenStep(up[level], lower, down[level]);
		}
		plan.AddFullScreenStep(PASS_SCENE_TARGET, levels >= 2 ? up[0] : down[0]);
	}

	BloomStep BloomStepAt(BloomFilter filter, u32 step, u32 stepCount) {
		const bool gaussian = filter == BloomFilter::Gaussian;
		if (step + 1 >= stepCount) {
			return gaussian ? BloomStep::CompositeBilinear : BloomStep::Composite;
		}
		if (step == 0) {
			return gaussian ? BloomStep::PrefilterBilinear : BloomStep::Prefilter;
		}
		if (gaussian) {
			const u32 levels = (stepCount + 1) / 3;
			if (step < 2 * levels - 1) {
				return step % 2 == 1 ? BloomStep::BlurHorizontal : BloomStep::BlurVertical;
			}
			return BloomStep::UpsampleBilinear;
		}
		return step < stepCount / 2 ? BloomStep::Downsample : BloomStep::Upsample;
	}

} // namespace Shalltear::PostProcessOps
