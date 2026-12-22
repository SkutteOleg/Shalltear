#include "Tools/TerrainDetailOps.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"

#include "Details/DetailFormat.h"
#include "Tools/TerrainEditing.h"

#include <algorithm>
#include <format>

namespace Shalltear::TerrainEditor {

	namespace {

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		Vector<TerrainDetail> CopyDetails(const TerrainAsset& asset) {
			Vector<TerrainDetail> out{GetMemoryResource(MemTag::Editor)};
			out.assign(asset.details.begin(), asset.details.end());
			return out;
		}

		class TerrainDetailsCommand final : public TerrainCommand {
		public:
			TerrainDetailsCommand(const TerrainTools::HotTileSet* hot, Guid asset, Vector<TerrainDetail> before, Vector<TerrainDetail> after, u32 index,
								  std::string_view field, std::string_view label)
				: TerrainCommand(hot), _asset(asset), _before(std::move(before)), _after(std::move(after)), _index(index), _field(field), _label(label) {}

			void Apply() override { Set(_after); }
			void Revert() override { Set(_before); }
			str GetLabel() const override { return _label; }

			bool TryCoalesce(const IEditorCommand& next) override {
				const auto* incoming = dynamic_cast<const TerrainDetailsCommand*>(&next);
				if (!incoming || !(incoming->_asset == _asset) || incoming->_index != _index || _field.empty() || incoming->_field != _field) {
					return false;
				}
				_after = incoming->_after;
				return true;
			}
		private:
			void Set(const Vector<TerrainDetail>& details) {
				Asset* loaded = AssetDatabase::LoadAssetByGuid(_asset);
				if (loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
					auto& asset = *static_cast<TerrainAsset*>(loaded);
					asset.details.assign(details.begin(), details.end());
					EditorAssetOps::MarkDirty(Handle<Asset>(&asset));
				}
			}

			Guid _asset;
			Vector<TerrainDetail> _before;
			Vector<TerrainDetail> _after;
			u32 _index = 0;
			str _field;
			str _label;
		};

		bool Push(Terrain& terrain, Vector<TerrainDetail> after, u32 index, std::string_view field, std::string_view label) {
			const TerrainAsset* asset = terrain.GetAsset().Get();
			TerrainTools::EditorSource* source = FindEditorSource(terrain);
			if (!asset || !source || !source->GetHotTiles() || IsTerrainTaskRunning(*source->GetHotTiles())) {
				return false;
			}
			UndoSystem::Push(MakeUnique<TerrainDetailsCommand>(source->GetHotTiles().get(), asset->assetId, CopyDetails(*asset), std::move(after), index, field, label));
			return true;
		}

		str AssetName(const Guid& guid) {
			const str file = AssetDatabase::LookupPath(guid).GetFilename();
			if (file.empty()) {
				return "Missing";
			}
			const size_t dot = file.find_last_of('.');
			return dot == str::npos ? file : file.substr(0, dot);
		}

		Guid ImportedMaterial(const MeshAsset* mesh) {
			const u32 slot = mesh && !mesh->submeshes.empty() ? mesh->submeshes[0].materialSlot : 0;
			const Guid guid = mesh && slot < mesh->defaultMaterials.size() ? mesh->defaultMaterials[slot] : Guid{};
			// default material of engine meshes
			return AssetDatabase::LookupPath(guid).ToString().starts_with("engine://") ? Guid{} : guid;
		}

		void AdoptMaterial(TerrainDetail& detail, const Guid& material) {
			Asset* loaded = material.IsValid() ? AssetDatabase::LoadAssetByGuid(material) : nullptr;
			detail.material = {};
			if (loaded && loaded->GetAssetTypeId() == StringHash("MaterialAsset")) {
				detail.material = Handle<MaterialAsset>(static_cast<MaterialAsset*>(loaded));
				detail.healthyColor = Color::White();
				detail.dryColor = Color::White();
			}
		}

		UI::Widgets::MenuItem AddEntries(std::string_view label, StringHash type, TerrainDetailMode mode, u64 terrain) {
			UI::Widgets::MenuItem entry;
			entry.label = str(label);
			Vector<AssetBrowserOps::AssignableAsset> found{GetMemoryResource(MemTag::Editor)};
			AssetBrowserOps::CollectAssignableAssets(type, found);
			for (const AssetBrowserOps::AssignableAsset& asset : found) {
				UI::Widgets::MenuItem item;
				item.label = asset.display;
				item.onSelect = [terrain, mode, guid = asset.guid]() {
					if (Terrain* live = TerrainById(terrain)) {
						AddDetail(*live, mode, guid);
					}
				};
				entry.children.push_back(std::move(item));
			}
			entry.enabled = !entry.children.empty();
			return entry;
		}

	} // anonymous namespace

	Guid DetailAsset(const TerrainDetail& detail) {
		const Asset* drawn = detail.mode == TerrainDetailMode::Mesh ? static_cast<const Asset*>(detail.mesh.Get()) : static_cast<const Asset*>(detail.texture.Get());
		return drawn ? drawn->assetId : Guid{};
	}

	str DetailName(const TerrainDetail& detail) {
		return detail.IsFree() ? str("Free") : AssetName(DetailAsset(detail));
	}

	Guid DetailMaterialAsset(const TerrainDetail& detail) {
		const MaterialAsset* material = detail.material.Get();
		return material ? material->assetId : Guid{};
	}

	str DetailMaterialName(const TerrainDetail& detail) {
		return detail.material.IsValid() ? AssetName(DetailMaterialAsset(detail)) : str("None");
	}

	bool AddDetail(Terrain& terrain, TerrainDetailMode mode, const Guid& drawn) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		Asset* loaded = drawn.IsValid() ? AssetDatabase::LoadAssetByGuid(drawn) : nullptr;
		if (!asset || !loaded) {
			return false;
		}
		TerrainDetail detail;
		detail.mode = mode;
		if (mode == TerrainDetailMode::Mesh) {
			if (loaded->GetAssetTypeId() != StringHash("MeshAsset")) {
				return false;
			}
			detail.mesh = Handle<MeshAsset>(static_cast<MeshAsset*>(loaded));
			detail.minWidth = 0.8f;
			detail.maxWidth = 1.2f;
			detail.minHeight = 0.8f;
			detail.maxHeight = 1.2f;
			detail.bending = 0.0f;
			AdoptMaterial(detail, ImportedMaterial(detail.mesh.Get()));
		} else {
			if (loaded->GetAssetTypeId() != StringHash("TextureAsset")) {
				return false;
			}
			detail.texture = Handle<TextureAsset>(static_cast<TextureAsset*>(loaded));
		}
		Vector<TerrainDetail> after = CopyDetails(*asset);
		const auto free = std::find_if(after.begin(), after.end(), [](const TerrainDetail& listed) { return listed.IsFree(); });
		const u32 index = static_cast<u32>(free - after.begin());
		if (index >= TerrainImpl::MAX_DETAIL_KINDS) {
			return false;
		}
		if (free == after.end()) {
			after.push_back(detail);
		} else {
			*free = detail;
		}
		if (!Push(terrain, std::move(after), index, {}, mode == TerrainDetailMode::Mesh ? "Add Detail Mesh" : "Add Grass Texture")) {
			return false;
		}
		if (TerrainEditorSettings* live = GetLiveSettings()) {
			live->paintDetailsKind = index;
			NoteSettingChanged("paintDetailsKind");
		}
		return true;
	}

	bool SetDetail(Terrain& terrain, u32 index, const TerrainDetail& value, std::string_view field) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		if (!asset || index >= asset->details.size() || asset->details[index].IsFree() || value.IsFree()) {
			return false;
		}
		Vector<TerrainDetail> after = CopyDetails(*asset);
		after[index] = value;
		return Push(terrain, std::move(after), index, field, "Edit Detail");
	}

	bool SetDetailMesh(Terrain& terrain, u32 index, Handle<MeshAsset> mesh) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		if (!asset || index >= asset->details.size() || !mesh.IsValid()) {
			return false;
		}
		TerrainDetail value = asset->details[index];
		if (DetailMaterialAsset(value) == ImportedMaterial(value.mesh.Get())) {
			AdoptMaterial(value, ImportedMaterial(mesh.Get()));
		}
		value.mesh = mesh;
		return SetDetail(terrain, index, value, "mesh");
	}

	bool RemoveDetail(Terrain& terrain, u32 index) {
		TerrainAsset* asset = terrain.GetAsset().Get();
		TerrainTools::EditorSource* source = FindEditorSource(terrain);
		if (!asset || !source || !source->GetHotTiles() || index >= asset->details.size() || IsTerrainTaskRunning(*source->GetHotTiles())) {
			return false;
		}
		if (!StartDetailClear(*source, static_cast<u16>(index), "Remove Detail")) {
			return false;
		}
		asset->details[index] = TerrainDetail{};
		while (!asset->details.empty() && asset->details.back().IsFree()) {
			asset->details.pop_back();
		}
		// asset should reach disk with cleared tile files
		EditorAssetOps::MarkDirty(Handle<Asset>(asset));
		EditorAssetOps::SaveAsset(Handle<Asset>(asset));
		return true;
	}

	void OpenAddDetailMenu(UI::Context& context, Vec2 anchorPx, u64 terrain) {
		UI::Widgets::MenuItem items[2] = {AddEntries("Add Grass Texture", StringHash("TextureAsset"), TerrainDetailMode::Grass, terrain),
										  AddEntries("Add Detail Mesh", StringHash("MeshAsset"), TerrainDetailMode::Mesh, terrain)};
		UI::Widgets::OpenMenu(context, anchorPx, items, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody));
	}

	void AskRemoveDetail(UI::Context& context, u64 terrain, u32 index) {
		const Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset || index >= asset->details.size() || asset->details[index].IsFree()) {
			return;
		}
		EditorDialogs::OpenConfirm(context, std::format("Remove the detail {} from this terrain (its painted density cleared)?", DetailName(asset->details[index])),
								   "Remove (cannot be undone)", [terrain, index]() {
									   if (Terrain* live = TerrainById(terrain)) {
										   RemoveDetail(*live, index);
									   }
								   });
	}

} // namespace Shalltear::TerrainEditor
