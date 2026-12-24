#pragma once

#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Draw/Selection.h"
#include "Draw/TerrainGPU.h"
#include "Pages/PageFormat.h"

#include <span>

namespace Shalltear::TerrainImpl {

	// out has room for patches.size() records
	void WritePatchRecords(std::span<const SelectedPatch> patches, const TerrainGrid& grid, const Vec3& origin, const ProceduralLODView& lod,
						   f32 pixelError, GPUTerrainPatch* out);

} // namespace Shalltear::TerrainImpl
