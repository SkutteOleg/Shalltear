#include "Edit/TerrainEditOps.h"

#include "Pages/PageFormat.h"
#include "Sources/TileReader.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::TerrainTools {

	namespace {

		f32 Remap(const BrushShape& brush, f32 value) {
			const f32 span = brush.remapMax - brush.remapMin;
			f32 mapped = std::abs(span) > 1e-6f ? (value - brush.remapMin) / span : (value >= brush.remapMin ? 1.0f : 0.0f);
			mapped = std::clamp(mapped, 0.0f, 1.0f);
			return brush.invert ? 1.0f - mapped : mapped;
		}

		f32 MaskAt(const BrushShape& brush, f32 u, f32 v) {
			const f32 side = static_cast<f32>(brush.maskSide);
			const f32 fx = std::clamp(u * side - 0.5f, 0.0f, side - 1.0f);
			const f32 fz = std::clamp(v * side - 0.5f, 0.0f, side - 1.0f);
			const u32 x0 = static_cast<u32>(fx);
			const u32 z0 = static_cast<u32>(fz);
			const u32 x1 = std::min(x0 + 1, brush.maskSide - 1);
			const u32 z1 = std::min(z0 + 1, brush.maskSide - 1);
			const f32 tx = fx - static_cast<f32>(x0);
			const f32 tz = fz - static_cast<f32>(z0);
			const auto texel = [&brush](u32 x, u32 z) { return static_cast<f32>(brush.mask[static_cast<size_t>(z) * brush.maskSide + x]) / 255.0f; };
			const f32 low = texel(x0, z0) + (texel(x1, z0) - texel(x0, z0)) * tx;
			const f32 high = texel(x0, z1) + (texel(x1, z1) - texel(x0, z1)) * tx;
			return low + (high - low) * tz;
		}

	} // anonymous namespace

	void MakeFootprint(const BrushShape& brush, f32 radius, f32 angle, Footprint& out) {
		const f32 reach = std::max(radius, 0.5f);
		const i32 extent = static_cast<i32>(std::ceil(reach));
		out.x = -extent;
		out.z = -extent;
		out.width = static_cast<u32>(extent * 2 + 1);
		out.height = out.width;
		out.values.assign(static_cast<size_t>(out.width) * out.height, 0.0f);

		f32 table[FALLOFF_TABLE];
		for (u32 at = 0; at < FALLOFF_TABLE; ++at) {
			const f32 t = static_cast<f32>(at) / static_cast<f32>(FALLOFF_TABLE - 1);
			table[at] = brush.falloff && !brush.falloff->keys.empty() ? std::clamp(brush.falloff->Evaluate(t), 0.0f, 1.0f) : 1.0f - t;
		}
		const bool masked = !brush.mask.empty() && brush.maskSide > 0 && brush.mask.size() >= static_cast<size_t>(brush.maskSide) * brush.maskSide;
		const f32 maskRadius = reach * std::max(brush.radiusScale, 1e-3f);
		const f32 cosine = std::cos(angle);
		const f32 sine = std::sin(angle);
		for (i32 dz = -extent; dz <= extent; ++dz) {
			for (i32 dx = -extent; dx <= extent; ++dx) {
				const f32 distance = std::sqrt(static_cast<f32>(dx * dx + dz * dz)) / reach;
				if (distance > 1.0f) {
					continue;
				}
				f32 value = table[static_cast<u32>(distance * static_cast<f32>(FALLOFF_TABLE - 1) + 0.5f)];
				if (masked) {
					const f32 rx = (static_cast<f32>(dx) * cosine + static_cast<f32>(dz) * sine) / maskRadius;
					const f32 rz = (static_cast<f32>(dz) * cosine - static_cast<f32>(dx) * sine) / maskRadius;
					value *= std::abs(rx) <= 1.0f && std::abs(rz) <= 1.0f ? Remap(brush, MaskAt(brush, rx * 0.5f + 0.5f, rz * 0.5f + 0.5f)) : 0.0f;
				}
				out.values[static_cast<size_t>(dz + extent) * out.width + static_cast<size_t>(dx + extent)] = value;
			}
		}
	}

	const Footprint& FootprintCache::Get(const BrushShape& brush, f32 radius, f32 angle) {
		if (!_valid || brush.identity != _identity || radius != _radius || angle != _angle) {
			MakeFootprint(brush, radius, angle, _footprint);
			_identity = brush.identity;
			_radius = radius;
			_angle = angle;
			_valid = true;
			++_builds;
		}
		return _footprint;
	}

	f32 RaiseStepsPerDab(f32 radiusMeters, f32 heightStep) {
		return heightStep > 0.0f ? RAISE_RATE * radiusMeters * DAB_SECONDS / heightStep : 0.0f;
	}

	f32 HalfLifeFraction(f64 elapsed, f32 halfSeconds) {
		if (elapsed <= 0.0 || halfSeconds <= 0.0f) {
			return elapsed > 0.0 ? 1.0f : 0.0f;
		}
		return static_cast<f32>(1.0 - std::exp2(-elapsed / static_cast<f64>(halfSeconds)));
	}

	i32 SmoothReach(f32 radiusSamples) {
		return std::max(1, static_cast<i32>(std::lround(radiusSamples * 0.5f)));
	}

	f32 StepsOf(const TerrainImpl::TerrainGrid& grid, f32 meters) {
		return (meters - grid.heightBase) / grid.heightStep;
	}

	f32 MetersOf(const TerrainImpl::TerrainGrid& grid, f32 steps) {
		return grid.heightBase + steps * grid.heightStep;
	}

	f32 TargetSteps(const TerrainImpl::TerrainGrid& grid, f32 height, f32 originY, bool local) {
		return StepsOf(grid, local ? height : height - originY);
	}

	bool HeightAt(TileReader& reader, Vec2 local, f32& outSteps) {
		const TerrainImpl::TerrainGrid& grid = reader.GetGrid();
		const f32 fx = local.x / grid.spacing;
		const f32 fz = local.y / grid.spacing;
		const i32 x0 = static_cast<i32>(std::floor(fx));
		const i32 z0 = static_cast<i32>(std::floor(fz));
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * grid.tilePages);
		if (!reader.Find(FloorDivide(x0, cells), FloorDivide(z0, cells))) {
			return false;
		}
		Grid<u16> heights;
		str error;
		if (!reader.ReadHeights(SampleRect{x0, z0, x0 + 1, z0 + 1}, heights, error)) {
			return false;
		}
		const f32 tx = fx - static_cast<f32>(x0);
		const f32 tz = fz - static_cast<f32>(z0);
		const auto at = [&heights](i32 x, i32 z) { return static_cast<f32>(*heights.At(x, z)); };
		const f32 low = at(x0, z0) + (at(x0 + 1, z0) - at(x0, z0)) * tx;
		const f32 high = at(x0, z0 + 1) + (at(x0 + 1, z0 + 1) - at(x0, z0 + 1)) * tx;
		outSteps = low + (high - low) * tz;
		return true;
	}

	bool LayerAt(TileReader& reader, Vec2 local, u16& outLayer) {
		const TerrainImpl::TerrainGrid& grid = reader.GetGrid();
		const i32 x = static_cast<i32>(std::floor(local.x / grid.spacing));
		const i32 z = static_cast<i32>(std::floor(local.y / grid.spacing));
		const i32 cells = static_cast<i32>(TerrainImpl::PAGE_CELLS * grid.tilePages);
		if (!reader.Find(FloorDivide(x, cells), FloorDivide(z, cells))) {
			return false;
		}
		const SampleRect cell{x, z, x + 1, z + 1};
		Vector<u16> planes{GetMemoryResource(MemTag::Editor)};
		str error;
		if (!reader.ListPlanes(cell, planes, error)) {
			return false;
		}
		bool found = false;
		u32 most = 0;
		for (const u16 plane : planes) {
			Grid<u8> weight;
			if (plane == HOLE_PLANE || !reader.ReadPlane(cell, plane, weight, error)) {
				continue;
			}
			u32 sum = 0;
			for (const u8 value : weight.values) {
				sum += value;
			}
			if (!found || sum > most) {
				found = true;
				most = sum;
				outLayer = plane;
			}
		}
		return found;
	}

} // namespace Shalltear::TerrainTools
