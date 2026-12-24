#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/TextureFamily.h"
#include "Shalltear/Core/Types.h"

#include "Pages/CookedPages.h"
#include "Pages/PageSource.h"
#include "TerrainToolsAPI.h"

namespace Shalltear::TerrainTools {

	inline constexpr u32 ENCODER_VERSION = 3;

	struct EncodeCounters {
		u32 tilesEncoded = 0;
		u32 tilesCached = 0;
		u32 farEncoded = 0;
		u32 farCached = 0;
	};

	// page textures as RGBA8 chains, bytes appended to out
	SHALLTEAR_TERRAINTOOLS_API bool EncodePage(const TerrainImpl::PageData& page, const TerrainImpl::PageFormats& formats, Vector<u8>& out,
											   u32& outHeadSize, str& outError);

	SHALLTEAR_TERRAINTOOLS_API bool CookTilePages(const TerrainImpl::CookContext& context, i32 tileX, i32 tileZ, TextureFamily family,
												  TerrainImpl::CookedTileBytes& out, str& outError);
	SHALLTEAR_TERRAINTOOLS_API bool CookFarPages(const TerrainImpl::CookContext& context, TextureFamily family, TerrainImpl::CookedFarBytes& out,
												 str& outError);

	SHALLTEAR_TERRAINTOOLS_API EncodeCounters GetEncodeCounters();
	SHALLTEAR_TERRAINTOOLS_API void ReleaseCookReaders(f64 idleSeconds = 0.0);

} // namespace Shalltear::TerrainTools
