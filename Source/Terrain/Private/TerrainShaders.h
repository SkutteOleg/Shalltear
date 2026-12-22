#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::TerrainImpl {

	inline constexpr Guid TerrainMaterial{0xd8367393ea91d9cc, 0x546a8dd91fdea9d5};
	inline constexpr Guid DefaultLayer{0x5d3f1e0a7c2b4986, 0xa1e4c7d20b9f3e65};
	inline constexpr Guid DebugMaterial{0x0e7c5b2d94a1f836, 0xd9b3e60a1c72f45e};
	inline constexpr Guid WireMaterial{0x6f81d3b0a5c2e947, 0x28a4f7c1e90b5d36};
	inline constexpr Guid GrassDetailMaterial{0x59fdf5af3fa4d354, 0xa2465f849b20f55e};
	inline constexpr Guid MeshDetailMaterial{0x502c5e081c791be1, 0x8eee7247898dafa2};
	inline constexpr Guid DefaultMaterial{0xa7bb05359f19e1c7, 0xde8c21623bc85d05};
	inline constexpr Guid DetailDrawsKernel{0x12633e5474d300e5, 0x8ccb3a37686ff75c};
	inline constexpr const char* NO_HOLES_KEYWORD = "TERRAIN_NO_HOLES";
	inline constexpr const char* BRUSH_KEYWORD = "TERRAIN_BRUSH";
	inline constexpr const char* BRUSH_MASK_SLOT = "brushMask";

} // namespace Shalltear::TerrainImpl
