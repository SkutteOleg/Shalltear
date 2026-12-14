#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageSource.h"
#include "TerrainToolsAPI.h"

namespace Shalltear::TerrainTools {

	class TileReader;

	// level 0 keys only, density 0 where a sample is a hole
	SHALLTEAR_TERRAINTOOLS_API bool ReadPageDetails(TileReader& reader, TerrainImpl::PageKey key, Vector<TerrainImpl::PageDetailPlane>& out,
													str& outError);

	// level 0 keys only, none where a sample is a hole
	SHALLTEAR_TERRAINTOOLS_API bool ReadPageTrees(TileReader& reader, TerrainImpl::PageKey key, Vector<TerrainImpl::PageTree>& out, str& outError);

} // namespace Shalltear::TerrainTools
