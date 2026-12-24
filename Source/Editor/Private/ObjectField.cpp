#include "Shalltear/Editor/ObjectField.h"

#include "Shalltear/Core/Asset/Asset.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Component.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/SceneObject.h"

#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/TypeNameOps.h"

#include <format>

namespace Shalltear::ObjectField {

	namespace {

		struct Content {
			str caption;
			EditorPreviews::TypeBadge badge;
			std::string_view mark;
		};

		str TypeText(StringHash type) {
			const TypeInfo* info = TypeRegistry::FindType(type);
			str name = info && info->displayName ? str(info->displayName) : TypeNameOps::Lookup(type);
			constexpr std::string_view Suffix = "Asset";
			if (name.size() > Suffix.size() && name.ends_with(Suffix)) {
				name.resize(name.size() - Suffix.size());
			}
			return name;
		}

		str AbsentText(std::string_view state, StringHash type) {
			const str name = TypeText(type);
			return name.empty() ? str(state) : std::format("{} ({})", state, name);
		}

		str ProductName(std::string_view key) { return str(key.substr(key.rfind('/') + 1)); }

		Content DescribeAsset(const Guid& guid, const Asset* loaded, StringHash type) {
			if (const str file = AssetDatabase::LookupPath(guid).GetFilename(); !file.empty()) {
				EditorPreviews::TypeBadge badge = EditorPreviews::BadgeForFileName(file);
				if (loaded && loaded->GetAssetTypeId() == PrefabAsset::GetReflectType()->name &&
					static_cast<const PrefabAsset*>(loaded)->GetBasePrefab().IsValid()) {
					badge.icon = EditorIcons::Glyph::AssetPrefabVariant;
				}
				return {AssetBrowserOps::RenameStem(file), badge, {}};
			}
			if (loaded) {
				constexpr std::string_view Separator = " : ";
				const std::string_view place = loaded->virtualPath;
				const size_t at = place.find(Separator);
				return {at == str::npos ? TypeText(loaded->GetType()->name) : ProductName(place.substr(at + Separator.size())),
						EditorPreviews::BadgeForAssetType(loaded->GetAssetTypeId()),
						{}};
			}
			Vector<AssetProduct> products{GetMemoryResource(MemTag::Editor)};
			AssetDatabase::GetProducts(AssetDatabase::GetProductSource(guid), products);
			for (const AssetProduct& product : products) {
				if (product.guid == guid) {
					return {product.name.empty() ? ProductName(product.key) : product.name, EditorPreviews::BadgeForAssetType(product.type), {}};
				}
			}
			return {AbsentText("Missing", type), {}, {}};
		}

		Content DescribeObject(const Object& object, StringHash type) {
			const TypeInfo* info = object.GetType();
			if (TypeRegistry::IsDerivedFrom(info, Asset::GetReflectType())) {
				const Asset& asset = static_cast<const Asset&>(object);
				return DescribeAsset(asset.assetId, &asset, type);
			}
			if (TypeRegistry::IsDerivedFrom(info, SceneObject::GetReflectType())) {
				return {static_cast<const SceneObject&>(object).name,
						{EditorIcons::Glyph::SceneObject, EditorTheme::GetColor(EditorTheme::ColorToken::TextDim)},
						{}};
			}
			if (TypeRegistry::IsDerivedFrom(info, Component::GetReflectType())) {
				const SceneObject* owner = static_cast<const Component&>(object).GetOwner().Get();
				return {owner ? std::format("{} ({})", owner->name, TypeText(info->name)) : TypeText(info->name), {}, EditorIcons::ComponentIcons::For(info)};
			}
			return {TypeText(info->name), {}, {}};
		}

		Content Describe(const EditorPingTarget& target, StringHash type, std::string_view placeholder) {
			if (target.asset.IsValid()) {
				return DescribeAsset(target.asset, AssetDatabase::FindLoadedByGuid(target.asset), type);
			}
			if (target.object == 0) {
				return {placeholder.empty() ? AbsentText("None", type) : str(placeholder), {}, {}};
			}
			const Object* object = ObjectRegistry::Resolve(target.object);
			return object ? DescribeObject(*object, type) : Content{AbsentText("Missing", type), {}, {}};
		}

	} // anonymous namespace

	str GetCaption(const EditorPingTarget& target, StringHash type, std::string_view placeholder) {
		return Describe(target, type, placeholder).caption;
	}

	void SetTarget(UI::Context& context, const Parts& parts, const EditorPingTarget& target, StringHash type, std::string_view placeholder) {
		const Content content = Describe(target, type, placeholder);
		context.SetTextString(parts.caption, content.caption);
		const bool shown = context.HasIcon(parts.icon);
		if (content.mark.empty()) {
			EditorIcons::SetGlyph(context, parts.icon, content.badge.icon, content.badge.color, EditorIcons::GutterSizePx());
		} else {
			context.SetIcon(parts.icon, EditorIcons::GetVector(content.mark), EditorIcons::ComponentIcons::SizePx());
		}
		if (context.HasIcon(parts.icon) != shown) {
			UI::Style style = context.GetStyle(parts.icon);
			style.display = shown ? UI::Display::None : UI::Display::Flex;
			context.SetStyle(parts.icon, style);
		}
	}

} // namespace Shalltear::ObjectField
