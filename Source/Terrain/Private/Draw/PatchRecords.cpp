#include "Draw/PatchRecords.h"

#include <algorithm>

namespace Shalltear::TerrainImpl {

	void WritePatchRecords(std::span<const SelectedPatch> patches, const TerrainGrid& grid, const Vec3& origin, const ProceduralLODView& lod,
						   f32 pixelError, GPUTerrainPatch* out) {
		const f64 fromX = static_cast<f64>(origin.x) - static_cast<f64>(lod.origin.x);
		const f64 fromY = static_cast<f64>(origin.y) - static_cast<f64>(lod.origin.y);
		const f64 fromZ = static_cast<f64>(origin.z) - static_cast<f64>(lod.origin.z);
		for (size_t at = 0; at < patches.size(); ++at) {
			const SelectedPatch& patch = patches[at];
			const u32 local = patch.node - NodeFirst(patch.depth);
			const u32 nodeX = local & ((1u << patch.depth) - 1);
			const u32 nodeZ = local >> patch.depth;
			const u32 nodeSamples = PAGE_CELLS >> patch.depth;
			const f64 cell = static_cast<f64>(grid.spacing) * static_cast<f64>(1u << patch.page.level);
			const f64 cornerX = (static_cast<f64>(patch.page.x) * PAGE_CELLS + nodeX * nodeSamples) * cell;
			const f64 cornerZ = (static_cast<f64>(patch.page.z) * PAGE_CELLS + nodeZ * nodeSamples) * cell;
			GPUTerrainPatch record;
			record.relativeOrigin = Vec3(static_cast<f32>(cornerX + fromX), static_cast<f32>(fromY), static_cast<f32>(cornerZ + fromZ));
			record.page = patch.slot;
			record.cell = (nodeX * nodeSamples) | ((nodeZ * nodeSamples) << 12) | (static_cast<u32>(patch.level) << 24);
			std::copy(std::begin(patch.errors), std::end(patch.errors), record.errors);
			record.skirt = 2.0f * pixelError * (lod.perspective ? patch.farthest : 1.0f) / lod.scale;
			out[at] = record;
		}
	}

} // namespace Shalltear::TerrainImpl
