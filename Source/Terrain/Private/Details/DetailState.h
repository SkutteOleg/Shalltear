#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "Details/DetailDraws.h"
#include "Details/DetailField.h"
#include "Details/DetailFormat.h"
#include "Details/DetailGeneration.h"
#include "Details/DetailMaterials.h"

#include <utility>

namespace Shalltear::TerrainImpl {

	struct DetailState {
		Vector<DetailRule> rules{GetMemoryResource(MemTag::Scene)};
		Vector<DetailMaterial> materials{GetMemoryResource(MemTag::Scene)};
		DetailDraws draws;
		Vector<InstanceRange> ranges{GetMemoryResource(MemTag::Scene)};
		Vector<std::pair<const DetailPatch*, u32>> visible{GetMemoryResource(MemTag::Scene)};
		u16 itemKinds[MAX_DETAIL_KINDS] = {};
		u32 firstItem = 0;
		u32 itemCount = 0;
	};

	// rules[k] for kind k, density 0 for a free place
	void FillDetailRules(const TerrainAsset& asset, Vector<DetailRule>& out);

} // namespace Shalltear::TerrainImpl
