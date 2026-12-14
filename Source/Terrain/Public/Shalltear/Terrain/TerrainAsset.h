#pragma once

#include "Shalltear/Core/Asset/DataAsset.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include <memory>

namespace Shalltear {

	namespace TerrainImpl {
		struct TerrainAssetAccess;
		struct CookedTerrain;
	} // namespace TerrainImpl

	struct TerrainTileRef {
		i32 x = 0;
		i32 z = 0;
		Guid tile;
	};

	class SHALLTEAR_TERRAIN_API TerrainAsset : public DataAsset {
	public:
		SLT_REFLECT_CLASS(TerrainAsset)
		SLT_REFLECT_PARENT(DataAsset)
		SLT_CREATE_ASSET_MENU("Terrain/Terrain", ".slterrain")
		SLT_REFLECT_FIELD(spacing, SLT_READONLY)
		SLT_REFLECT_FIELD(heightBase, SLT_READONLY)
		SLT_REFLECT_FIELD(heightStep, SLT_READONLY)
		SLT_REFLECT_FIELD(tilePages, SLT_READONLY)
		SLT_REFLECT_ARRAY(layers, SLT_HIDDEN)
		SLT_REFLECT_ARRAY(tiles, SLT_HIDDEN)
		SLT_END_REFLECT()

		TerrainAsset() = default;
		~TerrainAsset() override;

		f32 spacing = 1.0f;
		// height = heightBase + sample * heightStep
		f32 heightBase = -128.0f;
		// must be a power of 2
		f32 heightStep = 1.0f / 128.0f;
		// level 0 pages a side per tile (1/2/4)
		u32 tilePages = 4;

		Vector<Handle<TerrainLayer>> layers{GetMemoryResource(MemTag::Asset)};

		// "x z guid" per tile, sorted by z then x
		Vector<str> tiles{GetMemoryResource(MemTag::Asset)};

		bool Import(const Path& sourcePath) override;
		bool Cook(CookWriter& descriptor, CookWriter& payload) const override;
		bool LoadCooked(CookReader& descriptor, CookReader& payload) override;
		bool CookImportState(CookWriter& importState) const override;

		u32 GetTileCount() const { return static_cast<u32>(tiles.size()); }
		bool GetTile(u32 index, TerrainTileRef& out) const;
		bool FindTile(i32 x, i32 z, Guid& outTile) const;
		bool SetTile(i32 x, i32 z, const Guid& tile);
		bool RemoveTile(i32 x, i32 z);
	private:
		friend struct TerrainImpl::TerrainAssetAccess;

		std::shared_ptr<const TerrainImpl::CookedTerrain> _cooked;
		u64 _layoutRevision = 0;
	};

} // namespace Shalltear
