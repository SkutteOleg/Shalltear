#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Serialization/BinarySerializer.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include "Assets/CookHooks.h"
#include "Assets/CookedAssets.h"
#include "Assets/TileAssetAccess.h"
#include "TerrainShaders.h"

#include <cstring>

namespace Shalltear {

	using namespace TerrainImpl;

	namespace {

		bool ValidTilePages(u32 tilePages) {
			return tilePages == 1 || tilePages == 2 || tilePages == 4;
		}

	} // anonymous namespace

	bool TerrainTileAsset::Cook(CookWriter& descriptor, CookWriter& payload) const {
		const TileCookHook hook = GetTileCookHook();
		i32 x = 0;
		i32 z = 0;
		const std::shared_ptr<const CookContext> context = hook ? FindCookContext(assetId, x, z) : nullptr;
		if (!context) {
			SLT_LOG_ERROR("Terrain", "tile '{}' can't be cooked ({})", virtualPath,
						  hook ? "it's in no terrain of the project" : "the editor's terrain encoder isn't loaded");
			return false;
		}
		CookedTileBytes bytes;
		str error;
		if (!hook(*context, x, z, descriptor.GetTextureFamily(), bytes, error)) {
			SLT_LOG_ERROR("Terrain", "tile '{}' can't be cooked: {}", virtualPath, error);
			return false;
		}
		descriptor.SetReferencesNotedOnly(true);
		descriptor.Write(bytes.header);
		descriptor.WriteBytes(bytes.entries.data(), bytes.entries.size() * sizeof(CookedPageEntry));
		payload.WriteBytes(bytes.payload.data(), bytes.payload.size());
		payload.SetResidency(PakResidency::Streamed);
		return true;
	}

	bool TerrainTileAsset::LoadCooked(CookReader& descriptor, CookReader& payload) {
		auto cooked = std::make_shared<CookedTile>();
		CookedTileHeader& header = cooked->header;
		if (!descriptor.Read(header) || header.recordVersion != COOKED_TILE_VERSION || !ValidTilePages(header.tilePages) ||
			header.pageCount != TilePageCount(header.tilePages) || !descriptor.ReadInto(cooked->entries, header.pageCount) ||
			!TakeCookedPayload(payload, cooked->payload)) {
			return false;
		}
		for (const CookedPageEntry& entry : cooked->entries) {
			if (u64{entry.offset} + entry.size > cooked->payload.size || entry.headSize > entry.size) {
				return false;
			}
		}
		_x = header.x;
		_z = header.z;
		_tilePages = header.tilePages;
		_cooked = std::move(cooked);
		return true;
	}

	bool TerrainTileAsset::CookImportState(CookWriter& importState) const {
		(void)importState;
		return false;
	}

	bool TerrainAsset::Cook(CookWriter& descriptor, CookWriter& payload) const {
		const Buffer blob = BinarySerializer::Serialize(this, GetType());
		if (!blob) {
			return false;
		}
		const std::shared_ptr<const CookContext> context = RegisterCookContext(*this);
		descriptor.SetReferencesNotedOnly(true);
		for (const CookTileFile& file : context->tiles) {
			descriptor.NoteAssetRef(file.tile);
		}
		for (const Handle<TerrainLayer>& layer : layers) {
			if (const TerrainLayer* loaded = layer.Get()) {
				descriptor.NoteAssetRef(loaded->assetId);
			}
		}
		// material of a terrain component with none set
		descriptor.NoteAssetRef(TerrainMaterial);
		bool grass = false;
		bool meshes = false;
		for (const TerrainDetail& detail : details) {
			const TextureAsset* texture = detail.mode == TerrainDetailMode::Grass ? detail.texture.Get() : nullptr;
			const MeshAsset* mesh = detail.mode == TerrainDetailMode::Mesh ? detail.mesh.Get() : nullptr;
			if (texture) {
				descriptor.NoteAssetRef(texture->assetId);
			}
			if (mesh) {
				descriptor.NoteAssetRef(mesh->assetId);
			}
			grass = grass || texture;
			meshes = meshes || mesh;
		}
		if (grass) {
			descriptor.NoteAssetRef(GrassDetailMaterial);
		}
		if (meshes) {
			descriptor.NoteAssetRef(MeshDetailMaterial);
		}
		for (const TerrainTreeKind& kind : trees) {
			if (const PrefabAsset* prefab = kind.prefab.Get()) {
				descriptor.NoteAssetRef(prefab->assetId);
			}
		}

		const TextureFamily family = descriptor.GetTextureFamily();
		CookedFarBytes far;
		if (!context->tiles.empty()) {
			const FarCookHook hook = GetFarCookHook();
			str error;
			if (!hook) {
				SLT_LOG_ERROR("Terrain", "'{}' can't be cooked (the editor's terrain encoder isn't loaded)", virtualPath);
				return false;
			}
			if (!hook(*context, family, far, error)) {
				SLT_LOG_ERROR("Terrain", "far pages of '{}' can't be cooked: {}", virtualPath, error);
				return false;
			}
		}

		const PageFormats formats = PageFormatsFor(family);
		descriptor.Write(static_cast<u32>(blob.size));
		descriptor.WriteBytes(blob.data, blob.size);
		descriptor.Write(COOKED_FAR_VERSION);
		descriptor.Write(static_cast<u8>(formats.normals));
		descriptor.Write(static_cast<u8>(formats.weights));
		descriptor.Write(static_cast<u32>(far.entries.size()));
		descriptor.WriteBytes(far.entries.data(), far.entries.size() * sizeof(CookedFarEntry));
		if (!far.payload.empty()) {
			payload.WriteBytes(far.payload.data(), far.payload.size());
			payload.SetResidency(PakResidency::Streamed);
		}
		return true;
	}

	bool TerrainAsset::LoadCooked(CookReader& descriptor, CookReader& payload) {
		u32 blobSize = 0;
		if (!descriptor.Read(blobSize)) {
			return false;
		}
		const u8* bytes = descriptor.ReadSpan(blobSize);
		if (!bytes) {
			return false;
		}
		Buffer owned(blobSize, MemTag::Asset);
		std::memcpy(owned.data, bytes, blobSize);
		if (!BinarySerializer::Deserialize(this, GetType(), owned)) {
			return false;
		}

		u16 version = 0;
		u8 normals = 0;
		u8 weights = 0;
		u32 count = 0;
		descriptor.Read(version);
		descriptor.Read(normals);
		descriptor.Read(weights);
		descriptor.Read(count);
		auto cooked = std::make_shared<CookedTerrain>();
		cooked->formats = PageFormats{static_cast<RHI::Format>(normals), static_cast<RHI::Format>(weights)};
		if (descriptor.Failed() || version != COOKED_FAR_VERSION || !ValidTilePages(tilePages) || !IsPageFormats(cooked->formats) ||
			!descriptor.ReadInto(cooked->far, count) || !TakeCookedPayload(payload, cooked->payload)) {
			return false;
		}
		for (const CookedFarEntry& entry : cooked->far) {
			if (entry.offset + entry.size > cooked->payload.size || entry.headSize > entry.size) {
				return false;
			}
		}
		_cooked = std::move(cooked);
		++_layoutRevision;
		return true;
	}

	bool TerrainAsset::CookImportState(CookWriter& importState) const {
		(void)importState;
		return false;
	}

} // namespace Shalltear
