#pragma once

#include "Shalltear/Core/Asset/Asset.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"

namespace Shalltear {

	namespace TerrainImpl {
		struct TileAssetAccess;
	} // namespace TerrainImpl

	class SHALLTEAR_TERRAIN_API TerrainTileAsset : public Asset {
	public:
		SLT_REFLECT_CLASS(TerrainTileAsset)
		SLT_REFLECT_PARENT(Asset)
		SLT_REFLECT_CREATABLE()
		SLT_END_REFLECT()

		TerrainTileAsset() = default;
		~TerrainTileAsset() override;

		StringHash GetAssetTypeId() const override;

		i32 GetTileX() const { return _x; }
		i32 GetTileZ() const { return _z; }
		u32 GetTilePages() const { return _tilePages; }
	private:
		friend struct TerrainImpl::TileAssetAccess;

		i32 _x = 0;
		i32 _z = 0;
		u32 _tilePages = 0;
	};

} // namespace Shalltear
