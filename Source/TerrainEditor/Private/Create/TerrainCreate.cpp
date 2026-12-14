#include "TerrainEditor.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/AuthoringDefaults.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/SceneAssetDrops.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"

#include "TerrainShaders.h"
#include "Tiles/TileFile.h"

#include <filesystem>
#include <format>

namespace Shalltear::TerrainEditor {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view DefaultName = "New Terrain";
		constexpr std::string_view ObjectName = "Terrain";
		constexpr std::string_view AssetExtension = ".slterrain";
		constexpr std::string_view TilesExtension = ".tiles";

		constexpr u32 NEW_TILE_PAGES = 4;
		constexpr f32 NEW_SPACING = 1.0f;
		constexpr f32 NEW_HEIGHT_BASE = -128.0f;
		constexpr f32 NEW_HEIGHT_STEP = 1.0f / 128.0f;

		struct WrittenTerrain {
			Path asset;
			Path tiles;
			Guid guid;
		};

		str Join(const Path& folder, std::string_view name) {
			str joined = folder.ToString();
			if (!joined.empty() && joined.back() != '/') {
				joined += '/';
			}
			return joined + str(name);
		}

		bool Exists(const Path& virtualPath) {
			std::error_code ec;
			return fs::exists(fs::path(FileSystem::Resolve(virtualPath).ToString()), ec);
		}

		str FreeStem(const Path& folder, std::string_view wanted) {
			for (u32 attempt = 0;; ++attempt) {
				const str stem = attempt == 0 ? str(wanted) : std::format("{} {}", wanted, attempt);
				if (!Exists(Path(Join(folder, stem + str(AssetExtension)))) && !Exists(Path(Join(folder, stem + str(TilesExtension))))) {
					return stem;
				}
			}
		}

		bool WriteTerrain(const Path& folder, std::string_view wanted, WrittenTerrain& out) {
			if (folder.ToString().empty() || FileSystem::Resolve(folder).ToString().empty()) {
				SLT_LOG_WARN("Terrain", "can't make a terrain (no project folder)");
				return false;
			}
			const str stem = FreeStem(folder, wanted);
			out.asset = Path(Join(folder, stem + str(AssetExtension)));
			out.tiles = Path(Join(folder, stem + str(TilesExtension)));
			const Path tilePath(Join(out.tiles, "x0_z0.slterraintile"));
			std::error_code ec;
			fs::create_directories(fs::path(FileSystem::Resolve(out.tiles).ToString()), ec);

			TerrainTools::TileData tile;
			const u16 flat = static_cast<u16>(-NEW_HEIGHT_BASE / NEW_HEIGHT_STEP);
			TerrainTools::MakeFlatTile(tile, NEW_TILE_PAGES, 0, 0, flat);
			str error;
			if (!TerrainTools::SaveTile(FileSystem::Resolve(tilePath), tile, error)) {
				SLT_LOG_WARN("Terrain", "couldn't write '{}': {}", tilePath.ToString(), error);
				return false;
			}
			const Guid tileGuid = AssetDatabase::EnsureAssetIdentity(tilePath);
			const str text = std::format(
				R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, )"
				R"("layers": [{{"_handle": true, "pointeeType": "TerrainLayer", "assetId": "{}"}}], "tiles": ["0 0 {}"]}})",
				NEW_SPACING, NEW_HEIGHT_BASE, NEW_HEIGHT_STEP, NEW_TILE_PAGES, TerrainImpl::DefaultLayer.ToString(), tileGuid.ToString());
			if (!tileGuid.IsValid() || !FileSystem::WriteTextFile(out.asset, text)) {
				SLT_LOG_WARN("Terrain", "couldn't write '{}'", out.asset.ToString());
				return false;
			}
			out.guid = AssetDatabase::EnsureAssetIdentity(out.asset);
			return out.guid.IsValid();
		}

		Handle<SceneObject> MakeObject(Handle<Scene> scene, Handle<SceneObject> parent, const Guid& asset) {
			Handle<SceneObject> object = SceneSystem::CreateObject(str(ObjectName), scene);
			SceneObject* live = object.Get();
			if (!live) {
				return {};
			}
			if (parent.IsValid()) {
				live->SetParent(parent);
			}
			if (Terrain* terrain = live->AddComponent<Terrain>().Get()) {
				AuthoringDefaults::Write(*terrain, AuthoringDefaults::StateFor(Terrain::GetReflectType()));
				Asset* loaded = AssetDatabase::LoadAssetByGuid(asset);
				if (loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
					terrain->SetAsset(Handle<TerrainAsset>(static_cast<TerrainAsset*>(loaded)));
				}
			}
			if (const TypeInfo* collider = TypeRegistry::FindType(StringHash("TerrainCollider"))) {
				if (Component* added = live->AddComponent(collider).Get()) {
					AuthoringDefaults::Write(*added, AuthoringDefaults::StateFor(collider));
				}
			}
			return object;
		}

		class CreateTerrainCommand final : public IEditorCommand {
		public:
			CreateTerrainCommand(Handle<Scene> scene, Handle<SceneObject> parent, Path folder)
				: _scene(scene), _parent(parent), _folder(std::move(folder)) {}

			~CreateTerrainCommand() override {
				if (!_stash.empty()) {
					std::error_code ec;
					fs::remove_all(_stash, ec);
				}
			}

			void Apply() override {
				if (!_written.guid.IsValid()) {
					if (!WriteTerrain(_folder, DefaultName, _written)) {
						return;
					}
				} else if (!Unstash()) {
					return;
				}
				_created = MakeObject(_scene, _parent, _written.guid);
			}

			void Revert() override {
				if (SceneObject* live = _created.Get()) {
					if (Terrain* terrain = live->GetComponent<Terrain>().Get()) {
						terrain->SetAsset({});
					}
					SceneSystem::Destroy(_created);
				}
				_created = {};
				Stash();
			}

			str GetLabel() const override { return "Create Terrain"; }
			Handle<Scene> GetAffectedScene() const override { return _scene; }
			Handle<SceneObject> GetCreated() const { return _created; }
		private:
			fs::path Physical(const Path& virtualPath) const { return fs::path(FileSystem::Resolve(virtualPath).ToString()); }

			void Stash() {
				if (!_written.guid.IsValid()) {
					return;
				}
				const fs::path stash = Physical(Path(std::format("project://Library/Terrain/Undo/{}", _written.guid.ToString())));
				std::error_code ec;
				fs::remove_all(stash, ec);
				fs::create_directories(stash, ec);
				const fs::path asset = Physical(_written.asset);
				fs::path meta = asset;
				meta += ".meta";
				fs::rename(asset, stash / asset.filename(), ec);
				fs::rename(meta, stash / meta.filename(), ec);
				fs::rename(Physical(_written.tiles), stash / Physical(_written.tiles).filename(), ec);
				_stash = stash;
				AssetDatabase::RebuildDatabase();
			}

			bool Unstash() {
				if (_stash.empty()) {
					return false;
				}
				const fs::path asset = Physical(_written.asset);
				fs::path meta = asset;
				meta += ".meta";
				std::error_code ec;
				fs::rename(_stash / asset.filename(), asset, ec);
				fs::rename(_stash / meta.filename(), meta, ec);
				fs::rename(_stash / Physical(_written.tiles).filename(), Physical(_written.tiles), ec);
				fs::remove_all(_stash, ec);
				_stash.clear();
				AssetDatabase::RebuildDatabase();
				return true;
			}

			Handle<Scene> _scene;
			Handle<SceneObject> _parent;
			Path _folder;
			WrittenTerrain _written;
			fs::path _stash;
			Handle<SceneObject> _created;
		};

		Handle<SceneObject> CreateFromMenu(Handle<Scene> scene, Handle<SceneObject> parent) {
			const Path folder = AssetBrowserOps::GetDefaultCreateFolder();
			if (folder.ToString().empty()) {
				SLT_LOG_WARN("Terrain", "can't make a terrain (no project folder)");
				return {};
			}
			auto command = MakeUnique<CreateTerrainCommand>(scene, parent, folder);
			CreateTerrainCommand* raw = command.get();
			UndoSystem::Push(std::move(command));
			return raw->GetCreated();
		}

		Guid CreateFromBrowser(const Path& folder, const str& name) {
			WrittenTerrain written;
			return WriteTerrain(folder, name.empty() ? DefaultName : std::string_view(name), written) ? written.guid : Guid{};
		}

	} // anonymous namespace

	void RegisterCreation(const void* owner) {
		EditorSceneOps::RegisterCreateAction("3D Object", ObjectName, &CreateFromMenu, owner);
		AssetBrowserOps::RegisterCreateEntry("Terrain/Terrain", DefaultName, &CreateFromBrowser, owner);
		SceneAssetDrops::Register(TerrainAsset::GetReflectType()->name, Terrain::GetReflectType()->name, StringHash("_asset"), owner);
	}

} // namespace Shalltear::TerrainEditor
