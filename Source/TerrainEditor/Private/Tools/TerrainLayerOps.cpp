#include "Tools/TerrainLayerOps.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/DragDrop.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorAssetOps.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/EditorDragData.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/ObjectField.h"
#include "Shalltear/Editor/UndoSystem.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Pages/PageFormat.h"
#include "Tools/TerrainEditing.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>

namespace Shalltear::TerrainEditor {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view LayerExtension = ".slterrainlayer";
		constexpr UI::PopupFlags DIALOG_FLAGS = UI::PopupFlags::NoOutsideDismiss | UI::PopupFlags::Center | UI::PopupFlags::Scrim;

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		str Join(std::string_view folder, std::string_view name) {
			str joined(folder);
			if (!joined.empty() && joined.back() != '/') {
				joined += '/';
			}
			return joined + str(name);
		}

		bool Exists(const Path& virtualPath) {
			std::error_code ec;
			return fs::exists(fs::path(FileSystem::Resolve(virtualPath).ToString()), ec);
		}

		void SetLayers(TerrainAsset& asset, const Vector<Guid>& layers) {
			asset.layers.clear();
			for (const Guid& layer : layers) {
				Asset* loaded = layer.IsValid() ? AssetDatabase::LoadAssetByGuid(layer) : nullptr;
				const bool fits = loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainLayer::GetReflectType());
				asset.layers.push_back(fits ? Handle<TerrainLayer>(static_cast<TerrainLayer*>(loaded)) : Handle<TerrainLayer>{});
			}
			EditorAssetOps::MarkDirty(Handle<Asset>(&asset));
		}

		class TerrainLayersCommand final : public TerrainCommand {
		public:
			TerrainLayersCommand(const TerrainTools::HotTileSet* hot, Guid asset, Vector<Guid> before, Vector<Guid> after, std::string_view label)
				: TerrainCommand(hot), _asset(asset), _before(std::move(before)), _after(std::move(after)), _label(label) {}

			void Apply() override { Set(_after); }
			void Revert() override { Set(_before); }
			str GetLabel() const override { return _label; }
		private:
			void Set(const Vector<Guid>& layers) {
				Asset* loaded = AssetDatabase::LoadAssetByGuid(_asset);
				if (loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainAsset::GetReflectType())) {
					SetLayers(*static_cast<TerrainAsset*>(loaded), layers);
				}
			}

			Guid _asset;
			Vector<Guid> _before;
			Vector<Guid> _after;
			str _label;
		};

		bool PushList(Terrain& terrain, Vector<Guid> after, std::string_view label) {
			TerrainAsset* asset = terrain.GetAsset().Get();
			TerrainTools::EditorSource* source = FindEditorSource(terrain);
			if (!asset || !source || !source->GetHotTiles() || IsTerrainTaskRunning(*source->GetHotTiles())) {
				return false;
			}
			Vector<Guid> before{GetMemoryResource(MemTag::Editor)};
			ListLayers(*asset, before);
			UndoSystem::Push(MakeUnique<TerrainLayersCommand>(source->GetHotTiles().get(), asset->assetId, std::move(before), std::move(after), label));
			return true;
		}

		bool Remap(Terrain& terrain, Vector<Guid> after, Vector<i32> map, std::string_view text) {
			TerrainAsset* asset = terrain.GetAsset().Get();
			TerrainTools::EditorSource* source = FindEditorSource(terrain);
			if (!asset || !source || !source->GetHotTiles() || IsTerrainTaskRunning(*source->GetHotTiles())) {
				return false;
			}
			if (!StartLayerRemap(*source, std::move(map), str(text))) {
				return false;
			}
			// asset should reach disk with remapped tile files
			SetLayers(*asset, after);
			EditorAssetOps::SaveAsset(Handle<Asset>(asset));
			return true;
		}

		str TextureName(const Guid& texture) {
			return texture.IsValid() ? LayerName(texture) : str("None");
		}

		struct CreateDraft {
			u64 terrain = 0;
			LayerTextures textures;
			UI::ElementHandle card;
			UI::ElementHandle name;
		};

		bool TakesTexture(const UI::DragPayload& payload) {
			return ObjectField::TakesTexture(payload, RHI::TextureDimension::Texture2D);
		}

		void AddTextureRow(UI::Context& context, UI::ElementHandle parent, std::string_view label, std::string_view tooltip,
						   const std::shared_ptr<CreateDraft>& draft, Guid LayerTextures::* field) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(parent, row);
			UI::Style rowStyle;
			rowStyle.flexDirection = UI::FlexDirection::Row;
			rowStyle.alignItems = UI::Align::Center;
			rowStyle.margin = {0.0f, 2.0f, 0.0f, 2.0f};
			context.SetStyle(row, rowStyle);
			UI::ElementHandle name = context.CreateElement();
			context.AppendChild(row, name);
			UI::Style nameStyle;
			nameStyle.width = UI::Length::Pixel(84.0f);
			nameStyle.flexShrink = 0.0f;
			context.SetStyle(name, nameStyle);
			context.SetText(name, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
							EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), label);
			context.SetTooltip(name, tooltip);
			auto caption = std::make_shared<UI::ElementHandle>();
			UI::Context* contextPtr = &context;
			const auto set = [draft, field, caption, contextPtr](const Guid& texture) {
				draft->textures.*field = texture;
				if (contextPtr->IsAlive(*caption)) {
					contextPtr->SetTextString(*caption, TextureName(texture));
				}
			};
			const str shown = TextureName(draft->textures.*field);
			ObjectField::Desc desc;
			desc.caption = shown;
			desc.accepts = [](const UI::DragPayload& payload) { return TakesTexture(payload); };
			desc.onDrop = [set](const UI::DragPayload& payload, Vec2) {
				if (TakesTexture(payload)) {
					set(payload.data.As<AssetDragData>().guid);
				}
			};
			desc.pickTooltip = "Select Texture";
			desc.onPick = [contextPtr, set]() {
				Vector<AssetBrowserOps::AssignableAsset> textures{GetMemoryResource(MemTag::Editor)};
				AssetBrowserOps::CollectAssignableAssets(StringHash("TextureAsset"), textures);
				Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
				for (const AssetBrowserOps::AssignableAsset& texture : textures) {
					UI::Widgets::MenuItem item;
					item.label = texture.display;
					item.onSelect = [set, guid = texture.guid]() { set(guid); };
					items.push_back(std::move(item));
				}
				if (items.empty()) {
					UI::Widgets::MenuItem none;
					none.label = "No textures";
					none.enabled = false;
					items.push_back(std::move(none));
				}
				UI::Widgets::OpenMenu(*contextPtr, contextPtr->GetPointerPosition(), {items.data(), items.size()}, UISystem::GetDefaultFont(),
									  EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody));
			};
			desc.onClear = [set]() { set(Guid{}); };
			const ObjectField::Parts parts = ObjectField::Build(context, row, desc);
			UI::Style grow = context.GetStyle(parts.root);
			grow.flexGrow = 1.0f;
			context.SetStyle(parts.root, grow);
			*caption = parts.caption;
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

	} // anonymous namespace

	void ListLayers(const TerrainAsset& asset, Vector<Guid>& out) {
		out.clear();
		for (const Handle<TerrainLayer>& layer : asset.layers) {
			const TerrainLayer* live = layer.Get();
			out.push_back(live ? live->assetId : Guid{});
		}
	}

	str LayerName(const Guid& layer) {
		const str file = AssetDatabase::LookupPath(layer).GetFilename();
		if (file.empty()) {
			return "Missing";
		}
		const size_t dot = file.find_last_of('.');
		return dot == str::npos ? file : file.substr(0, dot);
	}

	Guid WriteLayerAsset(const Path& folder, std::string_view name, const LayerTextures& textures) {
		const str wanted = name.empty() ? str("New Layer") : str(name);
		Path path;
		for (u32 attempt = 0;; ++attempt) {
			const str stem = attempt == 0 ? wanted : std::format("{} {}", wanted, attempt);
			path = Path(Join(folder.ToString(), stem + str(LayerExtension)));
			if (!Exists(path)) {
				break;
			}
		}
		const Guid guid = AssetDatabase::CreateAsset(path, TerrainLayer::GetReflectType()->name);
		Asset* loaded = guid.IsValid() ? AssetDatabase::LoadAssetByGuid(guid) : nullptr;
		if (!loaded || !TypeRegistry::IsDerivedFrom(loaded->GetType(), TerrainLayer::GetReflectType())) {
			SLT_LOG_WARN("Terrain", "couldn't make the layer '{}'", path.ToString());
			return {};
		}
		TerrainLayer& layer = *static_cast<TerrainLayer*>(loaded);
		const auto texture = [](const Guid& id) {
			Asset* found = id.IsValid() ? AssetDatabase::LoadAssetByGuid(id) : nullptr;
			return found && found->GetAssetTypeId() == StringHash("TextureAsset") ? Handle<TextureAsset>(static_cast<TextureAsset*>(found)) : Handle<TextureAsset>{};
		};
		layer.color = texture(textures.color);
		layer.normal = texture(textures.normal);
		layer.mask = texture(textures.mask);
		AssetDatabase::SaveAsset(loaded);
		return guid;
	}

	bool AddLayer(Terrain& terrain, const Guid& layer) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		if (!asset || !layer.IsValid()) {
			return false;
		}
		Vector<Guid> after{GetMemoryResource(MemTag::Editor)};
		ListLayers(*asset, after);
		if (after.size() >= TerrainImpl::NO_LAYER || std::find(after.begin(), after.end(), layer) != after.end()) {
			return false;
		}
		after.push_back(layer);
		const u32 added = static_cast<u32>(after.size() - 1);
		if (!PushList(terrain, std::move(after), "Add Layer")) {
			return false;
		}
		if (TerrainEditorSettings* live = GetLiveSettings()) {
			live->paintTextureLayer = added;
			NoteSettingChanged("paintTextureLayer");
		}
		return true;
	}

	bool ReplaceLayer(Terrain& terrain, u32 index, const Guid& layer) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		if (!asset || index >= asset->layers.size() || !layer.IsValid()) {
			return false;
		}
		Vector<Guid> after{GetMemoryResource(MemTag::Editor)};
		ListLayers(*asset, after);
		if (std::find(after.begin(), after.end(), layer) != after.end()) {
			return false;
		}
		after[index] = layer;
		return PushList(terrain, std::move(after), "Replace Layer");
	}

	bool MoveLayer(Terrain& terrain, u32 index, i32 offset) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		const i64 to = static_cast<i64>(index) + offset;
		if (!asset || index >= asset->layers.size() || to < 0 || to >= static_cast<i64>(asset->layers.size()) || offset == 0) {
			return false;
		}
		Vector<Guid> after{GetMemoryResource(MemTag::Editor)};
		ListLayers(*asset, after);
		std::swap(after[index], after[static_cast<size_t>(to)]);
		Vector<i32> map{GetMemoryResource(MemTag::Editor)};
		for (u32 at = 0; at < asset->layers.size(); ++at) {
			map.push_back(static_cast<i32>(at));
		}
		map[index] = static_cast<i32>(to);
		map[static_cast<size_t>(to)] = static_cast<i32>(index);
		return Remap(terrain, std::move(after), std::move(map), "Reorder Layers");
	}

	bool RemoveLayer(Terrain& terrain, u32 index) {
		const TerrainAsset* asset = terrain.GetAsset().Get();
		if (!asset || index >= asset->layers.size()) {
			return false;
		}
		Vector<Guid> after{GetMemoryResource(MemTag::Editor)};
		ListLayers(*asset, after);
		after.erase(after.begin() + index);
		Vector<i32> map{GetMemoryResource(MemTag::Editor)};
		for (u32 at = 0; at < asset->layers.size(); ++at) {
			map.push_back(at == index ? -1 : static_cast<i32>(at < index ? at : at - 1));
		}
		return Remap(terrain, std::move(after), std::move(map), "Remove Layer");
	}

	void OpenAddLayerMenu(UI::Context& context, Vec2 anchorPx, u64 terrain) {
		Vector<UI::Widgets::MenuItem> items{GetMemoryResource(MemTag::Editor)};
		UI::Context* contextPtr = &context;
		UI::Widgets::MenuItem create;
		create.label = "Create Layer...";
		create.onSelect = [contextPtr, terrain]() { OpenCreateLayer(*contextPtr, terrain); };
		items.push_back(std::move(create));
		UI::Widgets::MenuItem add;
		add.label = "Add Layer";
		Vector<Guid> listed{GetMemoryResource(MemTag::Editor)};
		if (const Terrain* found = TerrainById(terrain); const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr) {
			ListLayers(*asset, listed);
		}
		Vector<AssetBrowserOps::AssignableAsset> layers{GetMemoryResource(MemTag::Editor)};
		AssetBrowserOps::CollectAssignableAssets(TerrainLayer::GetReflectType()->name, layers);
		for (const AssetBrowserOps::AssignableAsset& layer : layers) {
			if (std::find(listed.begin(), listed.end(), layer.guid) != listed.end()) {
				continue;
			}
			UI::Widgets::MenuItem item;
			item.label = layer.display;
			item.onSelect = [terrain, guid = layer.guid]() {
				if (Terrain* found = TerrainById(terrain)) {
					AddLayer(*found, guid);
				}
			};
			add.children.push_back(std::move(item));
		}
		add.enabled = !add.children.empty();
		items.push_back(std::move(add));
		UI::Widgets::OpenMenu(context, anchorPx, {items.data(), items.size()}, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody));
	}

	void OpenCreateLayer(UI::Context& context, u64 terrain) {
		auto draft = std::make_shared<CreateDraft>();
		draft->terrain = terrain;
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
						EditorTheme::GetColor(EditorTheme::ColorToken::Text), "Create Layer");

		UI::ElementHandle nameRow = context.CreateElement();
		context.AppendChild(card, nameRow);
		UI::Style nameRowStyle;
		nameRowStyle.flexDirection = UI::FlexDirection::Row;
		nameRowStyle.alignItems = UI::Align::Center;
		nameRowStyle.margin = {0.0f, 2.0f, 0.0f, 2.0f};
		context.SetStyle(nameRow, nameRowStyle);
		UI::ElementHandle nameLabel = context.CreateElement();
		context.AppendChild(nameRow, nameLabel);
		UI::Style nameLabelStyle;
		nameLabelStyle.width = UI::Length::Pixel(84.0f);
		nameLabelStyle.flexShrink = 0.0f;
		context.SetStyle(nameLabel, nameLabelStyle);
		context.SetText(nameLabel, UISystem::GetDefaultFont(), EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody),
						EditorTheme::GetColor(EditorTheme::ColorToken::TextDim), "Name");
		UI::Widgets::TextFieldDesc nameDesc;
		nameDesc.text = "New Layer";
		nameDesc.font = UISystem::GetDefaultFont();
		nameDesc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontBody);
		draft->name = UI::Widgets::TextField(context, nameRow, nameDesc);
		UI::Style nameStyle = context.GetStyle(draft->name);
		nameStyle.flexGrow = 1.0f;
		context.SetStyle(draft->name, nameStyle);

		AddTextureRow(context, card, "Color", "Albedo in RGB", draft, &LayerTextures::color);
		AddTextureRow(context, card, "Normal", "Normal map (flat when empty)", draft, &LayerTextures::normal);
		AddTextureRow(context, card, "Mask", "Metallic/occlusion/height/smoothness in RGBA", draft, &LayerTextures::mask);

		UI::ElementHandle buttons = context.CreateElement();
		context.AppendChild(card, buttons);
		UI::Style buttonStyle;
		buttonStyle.flexDirection = UI::FlexDirection::Row;
		buttonStyle.justifyContent = UI::Align::End;
		buttonStyle.margin = {0.0f, 10.0f, 0.0f, 0.0f};
		context.SetStyle(buttons, buttonStyle);
		AddDialogButton(context, buttons, "Cancel", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddDialogButton(context, buttons, "Create", [contextPtr, draft]() {
			Terrain* found = TerrainById(draft->terrain);
			const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
			if (asset) {
				const str name = contextPtr->IsAlive(draft->name) ? contextPtr->GetTextString(draft->name) : str();
				const Guid layer = WriteLayerAsset(Path(Path(asset->virtualPath).GetDirectory()), name, draft->textures);
				if (layer.IsValid()) {
					AddLayer(*found, layer);
				}
			}
			contextPtr->ClosePopup(draft->card);
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void AskRemoveLayer(UI::Context& context, u64 terrain, u32 index) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset || index >= asset->layers.size()) {
			return;
		}
		Vector<Guid> layers{GetMemoryResource(MemTag::Editor)};
		ListLayers(*asset, layers);
		EditorDialogs::OpenConfirm(context, std::format("Remove the layer {} from this terrain (its weights given to the other layers)?", LayerName(layers[index])),
								   "Remove (cannot be undone)", [terrain, index]() {
									   if (Terrain* live = TerrainById(terrain)) {
										   RemoveLayer(*live, index);
									   }
								   });
	}

} // namespace Shalltear::TerrainEditor
