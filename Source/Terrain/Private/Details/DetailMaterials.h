#pragma once

#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAsset.h"

namespace Shalltear::TerrainImpl {

	inline constexpr const char* DETAIL_TEXTURE_SLOT = "detailTexture";
	inline constexpr const char* SURFACE_TEXTURE_SLOT = "baseColorTexture";

	enum class DetailProgram : u8 {
		None,
		Compact,
		Surface,
	};

	struct DetailMaterial {
		Handle<MaterialAsset> instance;
		Handle<MaterialAsset> source;
		u32 shaderVersion = 0;
		DetailProgram program = DetailProgram::None;
		TerrainDetailMode mode = TerrainDetailMode::Grass;
		const char* textureSlot = nullptr;
		const TextureAsset* texture = nullptr;
		Color healthy = Color::White();
		Color dry = Color::White();
		Color sizes = Color::White();
		f32 align = -1.0f;
		f32 bending = -1.0f;
		u64 refused = 0;
	};

	// kind's material, engine's when it can't draw details
	Guid DrawnDetailMaterial(const TerrainDetail& detail, DetailProgram& outProgram);

	MaterialAsset* SyncDetailMaterial(DetailMaterial& made, const TerrainDetail& detail);
	void DestroyDetailMaterial(DetailMaterial& made);

} // namespace Shalltear::TerrainImpl
