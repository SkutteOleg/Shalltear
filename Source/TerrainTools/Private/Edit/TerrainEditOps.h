#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/AnimationCurve.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "TerrainToolsAPI.h"

#include <span>

namespace Shalltear::TerrainImpl {
	struct TerrainGrid;
} // namespace Shalltear::TerrainImpl

namespace Shalltear::TerrainTools {

	class TileReader;

	inline constexpr f32 RAISE_RATE = 0.25f;
	inline constexpr f32 DAB_SECONDS = 1.0f / 60.0f;
	inline constexpr u32 FALLOFF_TABLE = 256;
	inline constexpr f32 SET_HEIGHT_HALF_SECONDS = 0.1f;
	inline constexpr f32 SMOOTH_HALF_SECONDS = 0.25f;
	// brush-sized bump should halve in SMOOTH_HALF_SECONDS
	inline constexpr f32 SMOOTH_MIX_HALF_SECONDS = SMOOTH_HALF_SECONDS / 4.0f;

	struct BrushShape {
		// red channel of a square mask
		std::span<const u8> mask;
		u32 maskSide = 0;
		// center (0) to edge (1)
		const AnimationCurve* falloff = nullptr;
		f32 radiusScale = 1.0f;
		f32 remapMin = 0.0f;
		f32 remapMax = 1.0f;
		bool invert = false;
		// must change when brush or fields change
		u64 identity = 0;
	};

	struct Footprint {
		// 1st sample, relative to dab's center sample
		i32 x = 0;
		i32 z = 0;
		u32 width = 0;
		u32 height = 0;
		Vector<f32> values{GetMemoryResource(MemTag::Editor)};

		f32 At(i32 sampleX, i32 sampleZ) const {
			const i32 column = sampleX - x;
			const i32 row = sampleZ - z;
			if (column < 0 || row < 0 || column >= static_cast<i32>(width) || row >= static_cast<i32>(height)) {
				return 0.0f;
			}
			return values[static_cast<size_t>(row) * width + static_cast<size_t>(column)];
		}
	};

	// radius in samples, angle in rads
	SHALLTEAR_TERRAINTOOLS_API void MakeFootprint(const BrushShape& brush, f32 radius, f32 angle, Footprint& out);

	class SHALLTEAR_TERRAINTOOLS_API FootprintCache {
	public:
		const Footprint& Get(const BrushShape& brush, f32 radius, f32 angle);
		u32 GetBuilds() const { return _builds; }
	private:
		Footprint _footprint;
		u64 _identity = 0;
		f32 _radius = -1.0f;
		f32 _angle = 0.0f;
		bool _valid = false;
		u32 _builds = 0;
	};

	// height steps at dab center, full opacity
	SHALLTEAR_TERRAINTOOLS_API f32 RaiseStepsPerDab(f32 radiusMeters, f32 heightStep);

	// fraction of a gap closed in elapsed, 1/2 in halfSeconds
	SHALLTEAR_TERRAINTOOLS_API f32 HalfLifeFraction(f64 elapsed, f32 halfSeconds);

	// half-width in samples of Smooth Height's box
	SHALLTEAR_TERRAINTOOLS_API i32 SmoothReach(f32 radiusSamples);

	// terrain-local meters <-> steps over heightBase
	SHALLTEAR_TERRAINTOOLS_API f32 StepsOf(const TerrainImpl::TerrainGrid& grid, f32 meters);
	SHALLTEAR_TERRAINTOOLS_API f32 MetersOf(const TerrainImpl::TerrainGrid& grid, f32 steps);
	// local: height over terrain's object, else world height
	SHALLTEAR_TERRAINTOOLS_API f32 TargetSteps(const TerrainImpl::TerrainGrid& grid, f32 height, f32 originY, bool local);

	// bilinear, in steps, through hot tiles
	SHALLTEAR_TERRAINTOOLS_API bool HeightAt(TileReader& reader, Vec2 local, f32& outSteps);
	// should match DeriveSurfaceMap's pick
	SHALLTEAR_TERRAINTOOLS_API bool LayerAt(TileReader& reader, Vec2 local, u16& outLayer);

} // namespace Shalltear::TerrainTools
