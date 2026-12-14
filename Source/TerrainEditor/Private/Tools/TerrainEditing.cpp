#include "Tools/TerrainEditing.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/SettingsPresentation.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include "Assets/TileExport.h"
#include "Brushes/TerrainBrush.h"
#include "TerrainRuntime.h"

#include <algorithm>

namespace Shalltear::TerrainEditor {

	namespace {

		class TerrainStrokeCommand final : public IEditorCommand {
		public:
			TerrainStrokeCommand(std::shared_ptr<TerrainTools::HotTileSet> hot, TerrainTools::StrokeUndo undo, std::string_view label)
				: _hot(std::move(hot)), _undo(std::move(undo)), _label(label), _bytes(_undo.GetBytes()) {}

			void Apply() override {
				if (!_applied) {
					Swap();
					_applied = true;
				}
			}

			void Revert() override {
				if (_applied) {
					Swap();
					_applied = false;
				}
			}

			str GetLabel() const override { return _label; }
			u64 GetMemoryBytes() const override { return _bytes; }
		private:
			void Swap() {
				str error;
				if (!TerrainTools::SwapStrokeBlocks(*_hot, _undo, error)) {
					SLT_LOG_WARN("Terrain", "a terrain edit couldn't be undone/redone: {}", error);
				}
				MarkHeatedDirty(*_hot);
			}

			std::shared_ptr<TerrainTools::HotTileSet> _hot;
			TerrainTools::StrokeUndo _undo;
			str _label;
			u64 _bytes = 0;
			bool _applied = true;
		};

		struct SourceSearch {
			const TerrainImpl::IPageSource* wanted = nullptr;
			const TerrainTools::EditorSource* candidate = nullptr;
			TerrainTools::EditorSource* found = nullptr;
		};

		const void* _owner = nullptr;

		bool ExportTile(const TerrainTileAsset& tile, const Path& physicalPath) {
			i32 x = 0;
			i32 z = 0;
			const std::shared_ptr<TerrainTools::HotTileSet> set = TerrainTools::FindHotTileSet(tile.assetId, x, z);
			TerrainTools::HotTile* hot = set ? set->Find(x, z) : nullptr;
			if (!hot || !hot->dirty) {
				return true;
			}
			hot->path = physicalPath;
			str error;
			if (!set->Save(*hot, error)) {
				SLT_LOG_ERROR("Terrain", "{}", error);
				return false;
			}
			set->Cool();
			return true;
		}

		bool IsAssetDirty(const Guid& asset) {
			Asset* loaded = AssetDatabase::FindLoadedByGuid(asset);
			return loaded && EditorAssetOps::IsDirty(Handle<Asset>(loaded));
		}

		void Poll(const FrameStageArgs&, void*) {
			u32 limit = GetSettings().unsavedTilesLimit;
			TerrainTools::ForEachHotTileSet(
				[](TerrainTools::HotTileSet& hot, void* user) {
					hot.SetLimit(*static_cast<const u32*>(user));
					MarkHeatedDirty(hot);
					Vector<TerrainImpl::TileCoord> coords{GetMemoryResource(MemTag::Editor)};
					hot.ListHot(coords);
					for (const TerrainImpl::TileCoord& coord : coords) {
						const TerrainTools::HotTile* tile = hot.Find(coord.x, coord.z);
						if (tile && tile->dirty && tile->strokes == 0 && tile->asset.IsValid() && !IsAssetDirty(tile->asset)) {
							hot.Discard(coord.x, coord.z);
						}
					}
				},
				&limit);
		}

	} // anonymous namespace

	const TerrainEditorSettings& GetSettings() {
		static const TerrainEditorSettings defaults;
		const TerrainEditorSettings* live = GetLiveSettings();
		return live ? *live : defaults;
	}

	TerrainEditorSettings* GetLiveSettings() {
		Vector<SettingsCategoryInfo> categories{GetMemoryResource(MemTag::Editor)};
		Settings::GetCategories(categories);
		for (const SettingsCategoryInfo& category : categories) {
			if (category.path == SettingsCategory && category.type == TerrainEditorSettings::GetReflectType()) {
				return static_cast<TerrainEditorSettings*>(category.live);
			}
		}
		return nullptr;
	}

	void NoteSettingChanged(std::string_view field) {
		Settings::NotifyChanged(SettingsCategory, field);
	}

	TerrainTools::EditorSource* FindEditorSource(Terrain& terrain) {
		TerrainImpl::TerrainRuntime* runtime = TerrainImpl::TerrainAccess::GetRuntime(terrain);
		if (!runtime || !runtime->IsInitialized()) {
			return nullptr;
		}
		SourceSearch search;
		search.wanted = &runtime->GetStore().GetSource();
		TerrainTools::EditorSource::ForEachLive(
			[](TerrainTools::EditorSource& source, void* user) {
				auto& state = *static_cast<SourceSearch*>(user);
				if (static_cast<const TerrainImpl::IPageSource*>(&source) == state.wanted) {
					state.found = &source;
				}
			},
			&search);
		return search.found;
	}

	bool IsSourceLive(const TerrainTools::EditorSource* source) {
		SourceSearch search;
		search.candidate = source;
		TerrainTools::EditorSource::ForEachLive(
			[](TerrainTools::EditorSource& live, void* user) {
				auto& state = *static_cast<SourceSearch*>(user);
				if (&live == state.candidate) {
					state.found = &live;
				}
			},
			&search);
		return source && search.found == source;
	}

	void MarkHeatedDirty(TerrainTools::HotTileSet& hot) {
		Vector<Guid> heated{GetMemoryResource(MemTag::Editor)};
		hot.TakeHeated(heated);
		for (const Guid& guid : heated) {
			if (Asset* tile = AssetDatabase::LoadAssetByGuid(guid)) {
				EditorAssetOps::MarkDirty(Handle<Asset>(tile));
				AssetDatabase::UnloadAsset(tile);
			}
		}
	}

	u32 SaveHotTiles(TerrainTools::HotTileSet& hot) {
		Vector<TerrainImpl::TileCoord> coords{GetMemoryResource(MemTag::Editor)};
		hot.ListHot(coords);
		u32 saved = 0;
		for (const TerrainImpl::TileCoord& coord : coords) {
			const TerrainTools::HotTile* tile = hot.Find(coord.x, coord.z);
			Asset* asset = tile && tile->dirty && tile->asset.IsValid() ? AssetDatabase::LoadAssetByGuid(tile->asset) : nullptr;
			if (asset) {
				EditorAssetOps::SaveAsset(Handle<Asset>(asset));
				AssetDatabase::UnloadAsset(asset);
				++saved;
			}
		}
		return saved;
	}

	void PushStroke(std::shared_ptr<TerrainTools::HotTileSet> hot, TerrainTools::StrokeUndo undo, std::string_view label) {
		if (!hot || undo.IsEmpty()) {
			return;
		}
		UndoSystem::Push(MakeUnique<TerrainStrokeCommand>(std::move(hot), std::move(undo), label));
	}

	void RegisterEditing(const void* owner) {
		_owner = owner;
		// declared importers need the type registered
		TerrainBrush::GetReflectType();
		Settings::DeclareCategory<TerrainEditorSettings>(SettingsCategory, SettingScope::User);
		SettingsCategoryPresentation page;
		page.label = "Terrain";
		page.tooltip = "Terrain tools on this computer.";
		page.audience = SettingsAudience::EditorOnly;
		page.keywords = "terrain sculpt brush tile undo";
		page.order = 40;
		SettingsPresentation::RegisterCategory(SettingsCategory, std::move(page), owner);
		const auto field = [owner](std::string_view name, std::string_view label, std::string_view tooltip) {
			SettingsFieldPresentation presentation;
			presentation.label = str(label);
			presentation.tooltip = str(tooltip);
			SettingsPresentation::RegisterField(SettingsCategory, name, std::move(presentation), owner);
		};
		field("unsavedTilesLimit", "Unsaved Tiles Limit", "Unsaved tiles allowed before a save prompt.");
		TerrainImpl::SetTileExportHook(&ExportTile, owner);
		FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Early, &Poll, nullptr, owner);
	}

	void ShutdownEditing() {
		TerrainImpl::ClearTileExportHookOwnedBy(_owner);
		_owner = nullptr;
	}

} // namespace Shalltear::TerrainEditor
