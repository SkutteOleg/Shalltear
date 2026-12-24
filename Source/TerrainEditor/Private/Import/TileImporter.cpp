#include "TerrainEditor.h"

#include "Assets/TileAssetAccess.h"
#include "Tiles/TileFile.h"

#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include "Shalltear/Terrain/TerrainTileAsset.h"

namespace Shalltear::TerrainEditor {

	namespace {

		class TileImporter final : public IAssetImporter {
		public:
			StringHash GetAssetType() const override { return TerrainTileAsset::GetReflectType()->name; }

			Asset* Import(const Path& sourcePath) override {
				TerrainTools::TileHeader header;
				if (!TerrainTools::LoadTileHeader(sourcePath, header) || header.version == 0 || header.version > TerrainTools::TILE_FILE_VERSION) {
					SLT_LOG_ERROR("Terrain", "'{}' isn't a terrain tile readable by this editor", sourcePath.ToString());
					return nullptr;
				}
				TerrainTileAsset* asset = New<TerrainTileAsset>(MemTag::Asset);
				TerrainImpl::TileAssetAccess::SetPlace(*asset, header.x, header.z, header.tilePages);
				return asset;
			}
		};

		TileImporter& GetTileImporter() {
			static TileImporter importer;
			return importer;
		}

	} // anonymous namespace

	void RegisterImporters(const void* owner) {
		AssetImporterRegistry::Register(GetTileImporter().GetAssetType(), &GetTileImporter(), {".slterraintile"}, owner);
	}

} // namespace Shalltear::TerrainEditor
