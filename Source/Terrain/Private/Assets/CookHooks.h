#pragma once

#include "Shalltear/Core/Types.h"

#include "Pages/CookedPages.h"

#include <memory>

namespace Shalltear {
	class TerrainAsset;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	void SetCookHooks(TileCookHook tiles, FarCookHook far, const void* owner);
	u32 ClearCookHooksOwnedBy(const void* owner);
	TileCookHook GetTileCookHook();
	FarCookHook GetFarCookHook();

	std::shared_ptr<const CookContext> RegisterCookContext(const TerrainAsset& asset);
	// null when tile is in no terrain of project
	std::shared_ptr<const CookContext> FindCookContext(const Guid& tile, i32& outX, i32& outZ);
	void ReleaseCookContexts();
	void ReleaseCookHooks();

} // namespace Shalltear::TerrainImpl
