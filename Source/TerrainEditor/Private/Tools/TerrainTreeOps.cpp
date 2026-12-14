#include "Tools/TerrainTreeOps.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"

#include "Edit/TerrainStroke.h"
#include "Pages/PageFormat.h"
#include "Sources/EditorSource.h"
#include "Tools/TerrainEditing.h"
#include "Trees/TreeField.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <memory>

namespace Shalltear::TerrainEditor {

	namespace {

		constexpr UI::PopupFlags DIALOG_FLAGS = UI::PopupFlags::NoOutsideDismiss | UI::PopupFlags::Center | UI::PopupFlags::Scrim;
		constexpr u32 MOST_MASS_PLACED = 1000000;

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		Vector<TerrainTreeKind> CopyTrees(const TerrainAsset& asset) {
			Vector<TerrainTreeKind> out{GetMemoryResource(MemTag::Editor)};
			out.assign(asset.trees.begin(), asset.trees.end());
			return out;
		}

		class TerrainTreesCommand final : public TerrainCommand {
		public:
			TerrainTreesCommand(const TerrainTools::HotTileSet* hot, Guid asset, Vector<TerrainTreeKind> before, Vector<TerrainTreeKind> after, str label)
				: TerrainCommand(hot), _asset(asset), _before(std::move(before)), _after(std::move(after)), _label(std::move(label)) {}

			void Apply() override { Set(_after); }
			void Revert() override { Set(_before); }
			str GetLabel() const override { return _label; }
		private:
			void Set(const Vector<TerrainTreeKind>& trees) {
				Asset* loaded = AssetDatabase::LoadAssetByGuid(_asset);
				if (loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
					auto& asset = *static_cast<TerrainAsset*>(loaded);
					asset.trees.assign(trees.begin(), trees.end());
					EditorAssetOps::MarkDirty(Handle<Asset>(&asset));
				}
			}

			Guid _asset;
			Vector<TerrainTreeKind> _before;
			Vector<TerrainTreeKind> _after;
			str _label;
		};

		UI::ElementHandle AddDialogRow(UI::Context& context, UI::ElementHandle card, std::string_view label) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(card, row);
			UI::Style rowStyle;
			rowStyle.flexDirection = UI::FlexDirection::Row;
			rowStyle.alignItems = UI::Align::Center;
			rowStyle.margin = {0.0f, 2.0f, 0.0f, 2.0f};
			context.SetStyle(row, rowStyle);
			UI::ElementHandle text = context.CreateElement();
			context.AppendChild(row, text);
			UI::Style textStyle;
			textStyle.width = UI::Length::Pixel(140.0f);
			textStyle.flexShrink = 0.0f;
			context.SetStyle(text, textStyle);
			context.SetText(text, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), label);
			return row;
		}

		void AddDialogButton(UI::Context& context, UI::ElementHandle row, std::string_view label, std::function<void()> onClick) {
			UI::Widgets::ButtonDesc desc;
			desc.label = label;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontRow);
			desc.onClick = std::move(onClick);
			UI::ElementHandle button = UI::Widgets::Button(context, row, desc);
			UI::Style style = context.GetStyle(button);
			style.margin = {6.0f, 0.0f, 0.0f, 0.0f};
			context.SetStyle(button, style);
		}

		struct MassPlaceDraft {
			u64 terrain = 0;
			Vector<TerrainImpl::TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle card;
			UI::ElementHandle count;
			bool keep = true;
		};

	} // anonymous namespace

	str TreeName(const TerrainTreeKind& kind) {
		const PrefabAsset* prefab = kind.prefab.Get();
		if (!prefab) {
			return "Free";
		}
		const str file = AssetDatabase::LookupPath(prefab->assetId).GetFilename();
		const size_t dot = file.find_last_of('.');
		return file.empty() ? str("Missing") : (dot == str::npos ? file : file.substr(0, dot));
	}

	bool AddTree(Terrain& terrain, const Guid& prefab) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		Asset* loaded = prefab.IsValid() ? AssetDatabase::LoadAssetByGuid(prefab) : nullptr;
		TerrainTools::EditorSource* source = FindEditorSource(terrain);
		if (!asset || !loaded || loaded->GetAssetTypeId() != StringHash("PrefabAsset") || !source || !source->GetHotTiles() ||
			IsTerrainTaskRunning(*source->GetHotTiles())) {
			return false;
		}
		TerrainTreeKind kind;
		kind.prefab = Handle<PrefabAsset>(static_cast<PrefabAsset*>(loaded));
		Vector<TerrainTreeKind> after = CopyTrees(*asset);
		const auto free = std::find_if(after.begin(), after.end(), [](const TerrainTreeKind& listed) { return listed.IsFree(); });
		const u32 index = static_cast<u32>(free - after.begin());
		if (index >= TerrainImpl::MAX_TREE_KINDS) {
			return false;
		}
		if (free == after.end()) {
			after.push_back(kind);
		} else {
			*free = kind;
		}
		UndoSystem::Push(MakeUnique<TerrainTreesCommand>(source->GetHotTiles().get(), asset->assetId, CopyTrees(*asset), std::move(after), "Add Tree"));
		if (TerrainEditorSettings* live = GetLiveSettings()) {
			live->paintTreesKind = index;
			NoteSettingChanged("paintTreesKind");
		}
		return true;
	}

	bool SetTreePrefab(Terrain& terrain, u32 index, const Guid& prefab) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		Asset* loaded = prefab.IsValid() ? AssetDatabase::LoadAssetByGuid(prefab) : nullptr;
		TerrainTools::EditorSource* source = FindEditorSource(terrain);
		if (!asset || !loaded || loaded->GetAssetTypeId() != StringHash("PrefabAsset") || !source || !source->GetHotTiles() || index >= asset->trees.size() ||
			asset->trees[index].IsFree()) {
			return false;
		}
		Vector<TerrainTreeKind> after = CopyTrees(*asset);
		after[index].prefab = Handle<PrefabAsset>(static_cast<PrefabAsset*>(loaded));
		UndoSystem::Push(MakeUnique<TerrainTreesCommand>(source->GetHotTiles().get(), asset->assetId, CopyTrees(*asset), std::move(after), "Replace Prefab"));
		return true;
	}

	bool RemoveTree(Terrain& terrain, u32 index) {
		TerrainAsset* asset = terrain.GetAsset().Get();
		TerrainTools::EditorSource* source = FindEditorSource(terrain);
		if (!asset || !source || !source->GetHotTiles() || index >= asset->trees.size() || IsTerrainTaskRunning(*source->GetHotTiles())) {
			return false;
		}
		if (!StartTreeClear(*source, static_cast<u16>(index), "Remove Tree")) {
			return false;
		}
		asset->trees[index] = TerrainTreeKind{};
		while (!asset->trees.empty() && asset->trees.back().IsFree()) {
			asset->trees.pop_back();
		}
		// asset should reach disk with cleared tile files
		EditorAssetOps::MarkDirty(Handle<Asset>(asset));
		EditorAssetOps::SaveAsset(Handle<Asset>(asset));
		return true;
	}

	bool MassPlaceTrees(Terrain& terrain, std::span<const TerrainImpl::TileCoord> tiles, u32 count, bool keepExisting) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		TerrainTools::EditorSource* source = FindEditorSource(terrain);
		const std::shared_ptr<TerrainTools::HotTileSet> hot = source ? source->GetHotTiles() : nullptr;
		const u32 kind = GetSettings().paintTreesKind;
		if (!asset || !hot || IsTerrainTaskRunning(*hot) || kind >= asset->trees.size() || asset->trees[kind].IsFree()) {
			return false;
		}
		const TerrainEditorSettings& settings = GetSettings();
		TerrainTools::StrokeParams params;
		params.tree = static_cast<u16>(kind);
		params.treeHeight = settings.treeHeight;
		params.treeHeightRandom = settings.treeHeightRandom;
		params.treeWidth = settings.treeWidth;
		params.treeWidthRandom = settings.treeWidthRandom;
		params.treeColorVariation = settings.treeColorVariation;
		params.lockTreeWidth = settings.lockTreeWidth;
		params.randomTreeRotation = settings.randomTreeRotation;
		TerrainTools::TerrainStroke stroke(hot, source->GetReader(), TerrainTools::StrokeOperation::PlaceTrees, TerrainTools::StrokeBrush{}, params,
										   static_cast<u64>(count) * 0x9E3779B97F4A7C15ull + 1);
		const std::span<const TerrainImpl::TileCoord> chosen = tiles.empty() ? source->GetTiles() : tiles;
		const bool placed = stroke.MassPlaceTrees(chosen, std::min(count, MOST_MASS_PLACED), keepExisting);
		stroke.End();
		if (!placed) {
			return false;
		}
		PushStroke(hot, std::move(stroke.GetUndo()), "Mass Place Trees");
		MarkHeatedDirty(*hot);
		return true;
	}

	void OpenAddTreeMenu(UI::Context& context, Vec2 anchorPx, u64 terrain) {
		Vector<AssetBrowserOps::AssignableAsset> found{GetMemoryResource(MemTag::Editor)};
		AssetBrowserOps::CollectAssignableAssets(StringHash("PrefabAsset"), found);
		Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
		for (const AssetBrowserOps::AssignableAsset& asset : found) {
			UI::Widgets::MenuItem item;
			item.label = asset.display;
			item.onSelect = [terrain, guid = asset.guid]() {
				if (Terrain* live = TerrainById(terrain)) {
					AddTree(*live, guid);
				}
			};
			items.push_back(std::move(item));
		}
		if (items.empty()) {
			UI::Widgets::MenuItem none;
			none.label = "No prefabs";
			none.enabled = false;
			items.push_back(std::move(none));
		}
		UI::Widgets::OpenMenu(context, anchorPx, {items.data(), items.size()}, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody));
	}

	void AskRemoveTree(UI::Context& context, u64 terrain, u32 index) {
		const Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset || index >= asset->trees.size() || asset->trees[index].IsFree()) {
			return;
		}
		EditorDialogs::OpenConfirm(context, std::format("Remove the tree {} from this terrain (its placed trees removed)?", TreeName(asset->trees[index])),
								   "Remove (cannot be undone)", [terrain, index]() {
									   if (Terrain* live = TerrainById(terrain)) {
										   RemoveTree(*live, index);
									   }
								   });
	}

	void OpenMassPlace(UI::Context& context, u64 terrain, std::span<const TerrainImpl::TileCoord> tiles) {
		auto draft = std::make_shared<MassPlaceDraft>();
		draft->terrain = terrain;
		draft->tiles.assign(tiles.begin(), tiles.end());
		draft->keep = GetSettings().massPlaceKeepExisting;
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = context.CreateElement();
		draft->card = card;
		UI::Style cardStyle;
		cardStyle.minWidth = UI::Length::Pixel(360.0f);
		context.SetStyle(card, cardStyle);
		context.AddClass(card, EditorTheme::Class::PopupCard);
		context.Events(card).onPopupClosed = [contextPtr, card]() { contextPtr->DestroyElementNextUpdate(card); };

		UI::ElementHandle title = context.CreateElement();
		context.AppendChild(card, title);
		UI::Style titleStyle;
		titleStyle.margin = {0.0f, 0.0f, 0.0f, 10.0f};
		context.SetStyle(title, titleStyle);
		context.SetText(title, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontHeading),
						EditorTheme::GetColor(EditorTheme::ColorToken::Text), "Mass Place Trees");

		UI::ElementHandle countRow = AddDialogRow(context, card, "Number of Trees");
		const str countText = std::format("{}", GetSettings().massPlaceCount);
		UI::Widgets::TextFieldDesc countDesc;
		countDesc.text = countText;
		countDesc.font = UISystem::GetDefaultFont();
		countDesc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
		draft->count = UI::Widgets::TextField(context, countRow, countDesc);
		UI::Style countStyle = context.GetStyle(draft->count);
		countStyle.flexGrow = 1.0f;
		context.SetStyle(draft->count, countStyle);
		UI::ElementHandle keepRow = AddDialogRow(context, card, "Keep Existing Trees");
		UI::Widgets::Checkbox(context, keepRow, draft->keep, [draft](bool value) { draft->keep = value; });

		UI::ElementHandle buttons = context.CreateElement();
		context.AppendChild(card, buttons);
		UI::Style buttonStyle;
		buttonStyle.flexDirection = UI::FlexDirection::Row;
		buttonStyle.justifyContent = UI::Align::End;
		buttonStyle.margin = {0.0f, 10.0f, 0.0f, 0.0f};
		context.SetStyle(buttons, buttonStyle);
		AddDialogButton(context, buttons, "Cancel", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddDialogButton(context, buttons, "Place", [contextPtr, draft]() {
			const str text = contextPtr->IsAlive(draft->count) ? contextPtr->GetTextString(draft->count) : str();
			u32 count = 0;
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), count);
			if (error == std::errc{} && count > 0) {
				if (TerrainEditorSettings* live = GetLiveSettings()) {
					live->massPlaceCount = count;
					live->massPlaceKeepExisting = draft->keep;
					NoteSettingChanged("massPlaceCount");
					NoteSettingChanged("massPlaceKeepExisting");
				}
				if (Terrain* found = TerrainById(draft->terrain)) {
					MassPlaceTrees(*found, draft->tiles, count, draft->keep);
				}
			}
			contextPtr->ClosePopup(draft->card);
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

} // namespace Shalltear::TerrainEditor
