#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "Details/DetailField.h"
#include "Details/DetailFormat.h"
#include "Details/DetailGeneration.h"

#include <utility>

namespace Shalltear::TerrainImpl {

	inline constexpr const char* DETAIL_TEXTURE_SLOT = "detailTexture";

	struct DetailMaterial {
		Handle<MaterialAsset> instance;
		TerrainDetailMode mode = TerrainDetailMode::Grass;
		const TextureAsset* texture = nullptr;
		Color healthy = Color::White();
		Color dry = Color::White();
		Color sizes = Color::White();
		f32 align = -1.0f;
		f32 bending = -1.0f;
	};

	struct DetailState {
		Vector<DetailRule> rules{GetMemoryResource(MemTag::Scene)};
		Vector<DetailMaterial> materials{GetMemoryResource(MemTag::Scene)};
		Vector<std::pair<const DetailPatch*, u32>> visible{GetMemoryResource(MemTag::Scene)};
		u16 itemKinds[MAX_DETAIL_KINDS] = {};
		u32 firstItem = 0;
		u32 itemCount = 0;
	};

	// rules[k] for kind k, density 0 for a free place
	void FillDetailRules(const TerrainAsset& asset, Vector<DetailRule>& out);
	void DestroyDetailMaterial(DetailMaterial& material);

} // namespace Shalltear::TerrainImpl
