#include "Assets/CookHooks.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include <atomic>
#include <format>
#include <map>
#include <mutex>

namespace Shalltear::TerrainImpl {

	namespace {

		struct Hooks {
			std::mutex mutex;
			TileCookHook tiles = nullptr;
			FarCookHook far = nullptr;
			const void* owner = nullptr;
			std::map<Guid, std::shared_ptr<const CookContext>> byTile;
		};

		Hooks& GetHooks() {
			[[clang::no_destroy]] static Hooks hooks;
			return hooks;
		}

		std::shared_ptr<const CookContext> Lookup(Hooks& hooks, const Guid& tile, i32& outX, i32& outZ) {
			std::lock_guard<std::mutex> lock(hooks.mutex);
			const auto found = hooks.byTile.find(tile);
			if (found == hooks.byTile.end()) {
				return nullptr;
			}
			for (const CookTileFile& file : found->second->tiles) {
				if (file.tile == tile) {
					outX = file.x;
					outZ = file.z;
					return found->second;
				}
			}
			return nullptr;
		}

	} // anonymous namespace

	void SetCookHooks(TileCookHook tiles, FarCookHook far, const void* owner) {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		hooks.tiles = tiles;
		hooks.far = far;
		hooks.owner = owner;
	}

	u32 ClearCookHooksOwnedBy(const void* owner) {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		if (!hooks.tiles || hooks.owner != owner) {
			return 0;
		}
		hooks.tiles = nullptr;
		hooks.far = nullptr;
		hooks.owner = nullptr;
		hooks.byTile.clear();
		return 1;
	}

	TileCookHook GetTileCookHook() {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		return hooks.tiles;
	}

	FarCookHook GetFarCookHook() {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		return hooks.far;
	}

	std::shared_ptr<const CookContext> RegisterCookContext(const TerrainAsset& asset) {
		static std::atomic<u64> revisions{0};
		auto context = std::make_shared<CookContext>();
		context->terrain = asset.assetId;
		context->revision = revisions.fetch_add(1, std::memory_order_relaxed) + 1;
		context->grid.spacing = asset.spacing;
		context->grid.heightBase = asset.heightBase;
		context->grid.heightStep = asset.heightStep;
		context->grid.tilePages = asset.tilePages;
		for (u32 index = 0; index < asset.GetTileCount(); ++index) {
			TerrainTileRef ref;
			if (!asset.GetTile(index, ref)) {
				continue;
			}
			const Path place = AssetDatabase::LookupPath(ref.tile);
			if (!place.ToString().empty()) {
				context->tiles.push_back(CookTileFile{ref.x, ref.z, ref.tile, FileSystem::Resolve(place)});
			}
		}
		const Path library = FileSystem::Resolve(Path(std::format("project://Library/Terrain/Cooked/{}", asset.assetId.ToString())));
		if (library.ToString().find("://") == str::npos) {
			context->cacheFolder = library;
		}

		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		for (const CookTileFile& file : context->tiles) {
			hooks.byTile[file.tile] = context;
		}
		return context;
	}

	std::shared_ptr<const CookContext> FindCookContext(const Guid& tile, i32& outX, i32& outZ) {
		Hooks& hooks = GetHooks();
		if (std::shared_ptr<const CookContext> context = Lookup(hooks, tile, outX, outZ)) {
			return context;
		}
		Vector<Guid> terrains{GetMemoryResource(MemTag::Asset)};
		AssetDatabase::FindAssets(TerrainAsset::GetReflectType()->name, terrains);
		for (const Guid& guid : terrains) {
			Asset* loaded = AssetDatabase::LoadAssetByGuid(guid);
			if (!loaded) {
				continue;
			}
			if (loaded->GetAssetTypeId() == TerrainAsset::GetReflectType()->name) {
				const TerrainAsset& terrain = *static_cast<const TerrainAsset*>(loaded);
				for (u32 index = 0; index < terrain.GetTileCount(); ++index) {
					TerrainTileRef ref;
					if (terrain.GetTile(index, ref) && ref.tile == tile) {
						RegisterCookContext(terrain);
						break;
					}
				}
			}
			AssetDatabase::UnloadAsset(loaded);
		}
		return Lookup(hooks, tile, outX, outZ);
	}

	void ReleaseCookContexts() {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		hooks.byTile.clear();
	}

	void ReleaseCookHooks() {
		Hooks& hooks = GetHooks();
		std::lock_guard<std::mutex> lock(hooks.mutex);
		hooks.tiles = nullptr;
		hooks.far = nullptr;
		hooks.owner = nullptr;
		hooks.byTile.clear();
	}

} // namespace Shalltear::TerrainImpl
