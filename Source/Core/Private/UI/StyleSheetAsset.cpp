#include "Shalltear/Core/UI/StyleSheetAsset.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/UI/FontAsset.h"
#include "Shalltear/Core/UI/Style.h"

#include "UI/StyleValidation.h"
#include "UI/UIInternal.h"

namespace Shalltear {

	StyleSheetAsset::~StyleSheetAsset() = default;

	namespace {

		constexpr std::string_view StarterSheet =
			"/* Shalltear style document. Selectors are simple (one tag, one .class,\n"
			"   one #id, one :pseudo + compounds of those).\n"
			"   Descendant combinators/selector lists are NOT supported.. for now */\n"
			".example {\n"
			"\tpadding: 8px;\n"
			"}\n";

		str Refuse(std::string_view what) {
			return str("<stylesheet>: ") + str(what);
		}

		struct AssetPath {
			str path;
			std::string_view type;
		};

		std::string_view AssetTypeOf(StringHash property) {
			if (property == StringHash("font-family")) {
				return "FontAsset";
			}
			return property == StringHash("text-sprites") ? "TextureAsset" : std::string_view{};
		}

		void CollectAssetPaths(std::string_view source, Vector<AssetPath>& out) {
			out.clear();
			UI::StyleSheet sheet;
			sheet.Parse(source);
			for (const UI::StyleRule& rule : sheet.GetRules()) {
				for (const UI::StyleProperty& property : rule.properties) {
					const std::string_view type = AssetTypeOf(property.name);
					const std::string_view name = UI::AssetNameOf(property.value);
					if (type.empty() || name.find("://") == std::string_view::npos) {
						continue;
					}
					if (std::none_of(out.begin(), out.end(), [name](const AssetPath& listed) { return listed.path == name; })) {
						out.push_back({str(name), type});
					}
				}
			}
		}

		void ReleaseAssets(Vector<StyleSheetAssetRef>& assets) {
			for (StyleSheetAssetRef& entry : assets) {
				if (Asset* asset = entry.asset.Get()) {
					AssetDatabase::UnloadAsset(asset);
				}
			}
			assets.clear();
		}

		Asset* AsType(Asset* loaded, std::string_view type) {
			if (loaded && loaded->GetAssetTypeId() == StringHash(type)) {
				return loaded;
			}
			if (loaded) {
				AssetDatabase::UnloadAsset(loaded);
			}
			return nullptr;
		}

	} // anonymous namespace

	bool StyleSheetAsset::Parse(std::string_view text, str& error) {
		source.clear();

		UI::StyleSheet sheet;
		sheet.Parse(text);
		if (sheet.GetRules().empty()) {
			error = Refuse("parsed no rules (a style document needs at least one 'selector { ... }' block)");
			return false;
		}

		for (const UI::StyleRule& rule : sheet.GetRules()) {
			for (const UI::StyleProperty& property : rule.properties) {
				if (property.name != StringHash("box-shadow")) {
					continue;
				}
				u32 count = UI::CountShadows(property.value);
				if (count > UI::Style::MAX_BOX_SHADOWS) {
					error = Refuse(str("'box-shadow: ") + property.value + str("' lists ") + str(std::to_string(count)) +
								   str(" shadows, the cap is ") + str(std::to_string(UI::Style::MAX_BOX_SHADOWS)));
					return false;
				}
			}
		}

		source = str(text);
		return true;
	}

	bool StyleSheetAsset::Cook(CookWriter& descriptor, CookWriter& payload) const {
		(void)payload;
		descriptor.Write(static_cast<u32>(assets.size()));
		for (const StyleSheetAssetRef& entry : assets) {
			const Asset* asset = entry.asset.Get();
			if (!asset || !asset->assetId.IsValid()) {
				SLT_LOG_ERROR("UI", "StyleSheetAsset: '{}' can't cook '{}' (never resolved)", virtualPath, entry.src);
				return false;
			}
			descriptor.WriteAssetRef(asset->assetId);
		}
		descriptor.WriteBytes(source.data(), source.size());
		return true;
	}

	bool StyleSheetAsset::LoadCooked(CookReader& descriptor, CookReader& payload) {
		(void)payload;
		u32 count = 0;
		descriptor.Read(count);
		if (descriptor.Failed() || count > descriptor.Remaining() / sizeof(Guid)) {
			return false;
		}
		Vector<Guid> guids{GetMemoryResource(MemTag::Asset)};
		for (u32 i = 0; i < count; ++i) {
			Guid guid{};
			descriptor.Read(guid);
			guids.push_back(guid);
		}
		const size_t size = descriptor.Remaining();
		const u8* bytes = size > 0 ? descriptor.ReadSpan(size) : nullptr;
		if (descriptor.Failed() || (size > 0 && !bytes)) {
			return false;
		}
		source.assign(bytes ? reinterpret_cast<const char*>(bytes) : "", size);
		Vector<AssetPath> paths{GetMemoryResource(MemTag::Asset)};
		CollectAssetPaths(source, paths);
		if (count != paths.size()) {
			SLT_LOG_ERROR("UI", "StyleSheetAsset: cooked '{}' has {} asset(s), its source has {}", virtualPath, count, paths.size());
			return false;
		}
		ReleaseAssets(assets);
		for (size_t i = 0; i < paths.size(); ++i) {
			Asset* asset = AsType(AssetDatabase::LoadAssetByGuid(guids[i]), paths[i].type);
			if (!asset) {
				SLT_LOG_ERROR("UI", "StyleSheetAsset: cooked '{}' uses '{}' (not in the package)", virtualPath, paths[i].path);
				ReleaseAssets(assets);
				return false;
			}
			assets.push_back(StyleSheetAssetRef{paths[i].path, Handle<Asset>(asset)});
		}
		return true;
	}

	void StyleSheetAsset::OnUnload() {
		ReleaseAssets(assets);
	}

	bool StyleSheetAsset::Import(const Path& sourcePath) {
		str text = FileSystem::ReadTextFile(sourcePath, MemTag::Asset);
		if (text.empty()) {
			SLT_LOG_ERROR("UI", "StyleSheetAsset: '{}' unreadable/empty", sourcePath.ToString());
			return false;
		}
		str error;
		if (!Parse(text, error)) {
			SLT_LOG_ERROR("UI", "StyleSheetAsset: '{}' rejected -> {}", sourcePath.ToString(), error);
			return false;
		}
		Vector<AssetPath> paths{GetMemoryResource(MemTag::Asset)};
		CollectAssetPaths(source, paths);
		for (const AssetPath& path : paths) {
			Asset* asset = AsType(AssetDatabase::LoadAsset(Path(path.path)), path.type);
			if (!asset) {
				SLT_LOG_WARN("UI", "StyleSheetAsset: '{}' uses '{}' (not a loadable {}, skipped)", sourcePath.ToString(), path.path, path.type);
				continue;
			}
			assets.push_back(StyleSheetAssetRef{path.path, Handle<Asset>(asset)});
		}
		return true;
	}

	bool StyleSheetAsset::Export(const Path& destPath) const {
		return FileSystem::WriteTextFile(destPath, source);
	}

	void StyleSheetAsset::AdoptReimport(Asset& fresh) {
		StyleSheetAsset& imported = static_cast<StyleSheetAsset&>(fresh);
		bool sameAssets = imported.assets.size() == assets.size();
		for (size_t i = 0; sameAssets && i < assets.size(); ++i) {
			sameAssets = imported.assets[i].src == assets[i].src && imported.assets[i].asset == assets[i].asset;
		}
		if (imported.source == source && sameAssets) {
			return;
		}
		std::swap(source, imported.source);
		std::swap(assets, imported.assets);
		++version;
	}

	Asset* StyleSheetImporter::Import(const Path& sourcePath) {
		StyleSheetAsset* asset = New<StyleSheetAsset>(MemTag::Asset);
		if (!asset->Import(sourcePath)) {
			Delete(asset);
			return nullptr;
		}
		return asset;
	}

	Asset* StyleSheetImporter::CreateAsset() {
		StyleSheetAsset* asset = New<StyleSheetAsset>(MemTag::Asset);
		asset->source = str(StarterSheet);
		return asset;
	}

} // namespace Shalltear

SLT_REGISTER_TYPE(Shalltear::StyleSheetAsset)
