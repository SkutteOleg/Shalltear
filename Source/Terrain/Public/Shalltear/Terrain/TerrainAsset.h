#pragma once

#include "Shalltear/Core/Asset/DataAsset.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include <memory>

namespace Shalltear {

	namespace TerrainImpl {
		struct TerrainAssetAccess;
		struct CookedTerrain;
	} // namespace TerrainImpl

	enum class TerrainDetailMode : u8 {
		Grass,
		Mesh,
	};

} // namespace Shalltear

SLT_REFLECT_ENUM(::Shalltear::TerrainDetailMode)
SLT_ENUM_VALUE(Grass)
SLT_ENUM_VALUE(Mesh)
SLT_END_ENUM()

namespace Shalltear {

	struct TerrainDetail {
		TerrainDetailMode mode = TerrainDetailMode::Grass;
		Handle<TextureAsset> texture;
		Handle<MeshAsset> mesh;
		// mesh surface (texture in its detailTexture/baseColorTexture) or shader with TerrainDetail.hlsli
		Handle<MaterialAsset> material;
		f32 density = 4.0f;
		f32 minWidth = 0.3f;
		f32 maxWidth = 0.6f;
		f32 minHeight = 0.25f;
		f32 maxHeight = 0.5f;
		Color healthyColor = Color(0.36f, 0.55f, 0.22f);
		Color dryColor = Color(0.72f, 0.66f, 0.38f);
		f32 noiseSpread = 8.0f;
		f32 alignToGround = 0.0f;
		u32 seed = 0;
		bool castShadows = false;
		f32 bending = 1.0f;

		SLT_REFLECT_VALUE(TerrainDetail)
		SLT_REFLECT_FIELD(mode)
		SLT_REFLECT_FIELD(texture)
		SLT_REFLECT_FIELD(mesh)
		SLT_REFLECT_FIELD(material)
		SLT_REFLECT_FIELD(density, SLT_RANGE(0.0f, 64.0f))
		SLT_REFLECT_FIELD(minWidth, SLT_RANGE(0.01f, 16.0f))
		SLT_REFLECT_FIELD(maxWidth, SLT_RANGE(0.01f, 16.0f))
		SLT_REFLECT_FIELD(minHeight, SLT_RANGE(0.01f, 16.0f))
		SLT_REFLECT_FIELD(maxHeight, SLT_RANGE(0.01f, 16.0f))
		SLT_REFLECT_FIELD(healthyColor)
		SLT_REFLECT_FIELD(dryColor)
		SLT_REFLECT_FIELD(noiseSpread, SLT_RANGE(0.1f, 1000.0f))
		SLT_REFLECT_FIELD(alignToGround, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(seed)
		SLT_REFLECT_FIELD(castShadows)
		SLT_REFLECT_FIELD(bending, SLT_RANGE(0.0f, 1.0f))
		SLT_END_REFLECT()

		bool IsFree() const { return !texture.IsValid() && !mesh.IsValid(); }
	};

	struct TerrainTreeKind {
		Handle<PrefabAsset> prefab;

		SLT_REFLECT_VALUE(TerrainTreeKind)
		SLT_REFLECT_FIELD(prefab)
		SLT_END_REFLECT()

		bool IsFree() const { return !prefab.IsValid(); }
	};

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
		SLT_REFLECT_ARRAY(details, SLT_HIDDEN)
		SLT_REFLECT_ARRAY(trees, SLT_HIDDEN)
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

		// tiles refer to kinds by index, a removed one left free
		Vector<TerrainDetail> details{GetMemoryResource(MemTag::Asset)};
		// tiles refer to kinds by index, a removed one left free
		Vector<TerrainTreeKind> trees{GetMemoryResource(MemTag::Asset)};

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
