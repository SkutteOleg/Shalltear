#include "Details/DetailGeneration.h"

#include <algorithm>
#include <array>
#include <cmath>

#pragma clang fp contract(off)

namespace Shalltear::TerrainImpl {

	namespace {

		// MurmurHash3's finalizer (public domain)
		constexpr u32 Mix(u32 value) {
			value ^= value >> 16;
			value *= 0x85EBCA6Bu;
			value ^= value >> 13;
			value *= 0xC2B2AE35u;
			value ^= value >> 16;
			return value;
		}

		constexpr u32 CellSeed(i32 cellX, i32 cellZ, u32 kind, u32 seed) {
			u32 hash = Mix(static_cast<u32>(cellX) * 0x9E3779B1u + 0x632BE5ABu);
			hash = Mix(hash ^ (static_cast<u32>(cellZ) * 0x85EBCA77u));
			hash = Mix(hash ^ (kind * 0xC2B2AE3Du));
			return Mix(hash ^ seed);
		}

		f32 Unit(u32 bits) {
			return static_cast<f32>(bits >> 8) * (1.0f / 16777216.0f);
		}

		f32 Smooth(f32 t) {
			return t * t * (3.0f - 2.0f * t);
		}

		f32 Lattice(i32 x, i32 z, u32 seed) {
			return Unit(Mix(static_cast<u32>(x) * 0x27D4EB2Fu ^ Mix(static_cast<u32>(z) * 0x165667B1u ^ seed)));
		}

		f32 TintNoise(f32 x, f32 z, f32 spread, u32 seed) {
			const f32 fx = x / std::max(spread, 0.01f);
			const f32 fz = z / std::max(spread, 0.01f);
			const f32 ix = std::floor(fx);
			const f32 iz = std::floor(fz);
			const f32 tx = Smooth(fx - ix);
			const f32 tz = Smooth(fz - iz);
			const i32 x0 = static_cast<i32>(ix);
			const i32 z0 = static_cast<i32>(iz);
			const f32 a = Lattice(x0, z0, seed);
			const f32 b = Lattice(x0 + 1, z0, seed);
			const f32 c = Lattice(x0, z0 + 1, seed);
			const f32 d = Lattice(x0 + 1, z0 + 1, seed);
			const f32 near = a + (b - a) * tx;
			const f32 far = c + (d - c) * tx;
			return near + (far - near) * tz;
		}

		// must match CellHeight in PageFormat.h, copied for pragma above to apply
		f32 CellMeters(f32 h00, f32 h10, f32 h01, f32 h11, f32 tx, f32 tz) {
			if (tx + tz <= 1.0f) {
				return h00 + (h10 - h00) * tx + (h01 - h00) * tz;
			}
			return h11 + (h01 - h11) * (1.0f - tx) + (h10 - h11) * (1.0f - tz);
		}

		i8 Slope(f32 rise) {
			return static_cast<i8>(std::clamp(std::round(rise * DETAIL_SLOPE_SCALE), -127.0f, 127.0f));
		}

	} // anonymous namespace

	void GenerateDetailPatch(const DetailInputs& inputs, const TerrainGrid& grid, u32 patchX, u32 patchZ, const DetailRule& rule,
							 Vector<GPUDetailInstance>& out) {
		out.clear();
		if (inputs.heights.size() != PAGE_SAMPLE_COUNT || inputs.density.size() != PAGE_SAMPLE_COUNT || !(rule.density > 0.0f) ||
			patchX >= DETAIL_PATCHES_PER_PAGE || patchZ >= DETAIL_PATCHES_PER_PAGE) {
			return;
		}
		const bool surface = inputs.surface.size() == static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS;
		const f32 perCell = rule.density * grid.spacing * grid.spacing / (4.0f * 255.0f);
		const u32 firstX = patchX * DETAIL_PATCH_CELLS;
		const u32 firstZ = patchZ * DETAIL_PATCH_CELLS;
		const i32 pageCellX = inputs.page.x * static_cast<i32>(PAGE_CELLS);
		const i32 pageCellZ = inputs.page.z * static_cast<i32>(PAGE_CELLS);
		const u32 tintSeed = Mix(rule.seed ^ (rule.kind * 0x9E3779B9u));
		std::array<u32, 257> starts{};

		for (u32 z = 0; z < DETAIL_PATCH_CELLS; ++z) {
			for (u32 x = 0; x < DETAIL_PATCH_CELLS; ++x) {
				const u32 cellX = firstX + x;
				const u32 cellZ = firstZ + z;
				if (surface && inputs.surface[static_cast<size_t>(cellZ) * PAGE_CELLS + cellX] == NO_LAYER) {
					continue;
				}
				const size_t s00 = static_cast<size_t>(cellZ) * PAGE_SAMPLES + cellX;
				const size_t s01 = s00 + PAGE_SAMPLES;
				const u32 sum = static_cast<u32>(inputs.density[s00]) + inputs.density[s00 + 1] + inputs.density[s01] + inputs.density[s01 + 1];
				if (sum == 0) {
					continue;
				}
				const f32 expected = static_cast<f32>(sum) * perCell;
				const f32 whole = std::floor(expected);
				const u32 hash = CellSeed(pageCellX + static_cast<i32>(cellX), pageCellZ + static_cast<i32>(cellZ), rule.kind, rule.seed);
				const u32 count = std::min(static_cast<u32>(whole) + (Unit(hash) < expected - whole ? 1u : 0u), MAX_DETAILS_PER_CELL);
				const f32 h00 = grid.heightBase + static_cast<f32>(inputs.heights[s00]) * grid.heightStep;
				const f32 h10 = grid.heightBase + static_cast<f32>(inputs.heights[s00 + 1]) * grid.heightStep;
				const f32 h01 = grid.heightBase + static_cast<f32>(inputs.heights[s01]) * grid.heightStep;
				const f32 h11 = grid.heightBase + static_cast<f32>(inputs.heights[s01 + 1]) * grid.heightStep;
				for (u32 index = 0; index < count; ++index) {
					const u32 a = Mix(hash + (index + 1) * 0x9E3779B9u);
					const u32 b = Mix(a ^ 0x68E31DA4u);
					const u32 c = Mix(b ^ 0xB5297A4Du);
					const u32 placeX = a & (DETAIL_PLACE_STEPS - 1);
					const u32 placeZ = (a >> 11) & (DETAIL_PLACE_STEPS - 1);
					const f32 tx = (static_cast<f32>(placeX) + 0.5f) / static_cast<f32>(DETAIL_PLACE_STEPS);
					const f32 tz = (static_cast<f32>(placeZ) + 0.5f) / static_cast<f32>(DETAIL_PLACE_STEPS);
					GPUDetailInstance instance;
					instance.x = static_cast<u16>(x * DETAIL_PLACE_STEPS + placeX);
					instance.z = static_cast<u16>(z * DETAIL_PLACE_STEPS + placeZ);
					instance.y = CellMeters(h00, h10, h01, h11, tx, tz);
					const bool lower = tx + tz <= 1.0f;
					instance.slopeX = Slope((lower ? h10 - h00 : h11 - h01) / grid.spacing);
					instance.slopeZ = Slope((lower ? h01 - h00 : h11 - h10) / grid.spacing);
					instance.angle = static_cast<u8>(b);
					instance.width = static_cast<u8>(b >> 8);
					instance.tall = static_cast<u8>(b >> 16);
					instance.threshold = static_cast<u8>(c);
					const f32 worldX = (static_cast<f32>(pageCellX + static_cast<i32>(cellX)) + tx) * grid.spacing;
					const f32 worldZ = (static_cast<f32>(pageCellZ + static_cast<i32>(cellZ)) + tz) * grid.spacing;
					instance.tint = static_cast<u8>(std::lround(std::clamp(TintNoise(worldX, worldZ, rule.noiseSpread, tintSeed), 0.0f, 1.0f) * 255.0f));
					out.push_back(instance);
					++starts[static_cast<size_t>(instance.threshold) + 1];
				}
			}
		}

		const size_t live = out.size();
		const size_t padded = (live + DETAIL_CHUNK - 1) / DETAIL_CHUNK * DETAIL_CHUNK;
		for (size_t at = 1; at < starts.size(); ++at) {
			starts[at] += starts[at - 1];
		}
		Vector<GPUDetailInstance> sorted{out.get_allocator()};
		sorted.resize(padded);
		for (const GPUDetailInstance& instance : out) {
			sorted[starts[instance.threshold]++] = instance;
		}
		for (size_t at = live; at < padded; ++at) {
			sorted[at].threshold = 255;
			sorted[at].flags = DETAIL_FLAG_EMPTY;
		}
		out.swap(sorted);
	}

	u32 CountDetailInstances(std::span<const GPUDetailInstance> instances) {
		return static_cast<u32>(std::count_if(instances.begin(), instances.end(), [](const GPUDetailInstance& instance) {
			return (instance.flags & DETAIL_FLAG_EMPTY) == 0;
		}));
	}

	f32 DetailThresholdOf(const GPUDetailInstance& instance) {
		return (static_cast<f32>(instance.threshold) + 0.5f) / 256.0f;
	}

} // namespace Shalltear::TerrainImpl
