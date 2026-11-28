#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"
#include "Shalltear/Editor/PackageOps.h"

#include <span>
#include <string_view>
#include <utility>

namespace Shalltear::AndroidManifest {

	inline constexpr std::string_view FixedPartsPath = "engine://Android/AndroidManifest.xml";
	inline constexpr std::string_view PlayerActivity = "dev.shalltear.player.PlayerActivity";

	struct SHALLTEAR_EDITOR_API Element {
		str tag;
		Vector<std::pair<str, str>> attributes;
		Vector<Element> children;

		const str* Find(std::string_view name) const;
		void Set(std::string_view name, std::string_view value);
		void Remove(std::string_view name);
		Element* FindChild(std::string_view tag, std::string_view androidName = {});
	};

	struct Input {
		str packageName;
		str orientation;
		Vector<str> allowedOrientations;
		bool resizable = true;
		bool debuggable = false;
		bool logFile = false;
		bool icon = false;
		Vector<str> permissions;
		Vector<str> features;
		str additions;
		str additionsName;
		// package/debuggable/extractNativeLibs not allowed here by the Gradle plugin
		bool gradle = false;
	};

	// elements, attributes and comments, no text content
	SHALLTEAR_EDITOR_API bool Parse(std::string_view text, Element& out, str& error);

	SHALLTEAR_EDITOR_API str Write(const Element& root);

	SHALLTEAR_EDITOR_API bool Render(std::string_view fixedParts, const Input& input, str& out, str& error);

	SHALLTEAR_EDITOR_API str FindLauncherActivity(std::string_view manifest);

	SHALLTEAR_EDITOR_API str ScreenOrientationValue(std::string_view orientation, std::span<const str> allowed);

	SHALLTEAR_EDITOR_API void CollectPackageDeclarations(std::span<const PackageOps::PackageManifest> catalogue,
														 std::span<const PackageOps::ResolvedPackage> resolution, Vector<str>& permissions,
														 Vector<str>& features);

	SHALLTEAR_EDITOR_API str EscapeResourceText(std::string_view text);

	SHALLTEAR_EDITOR_API str RenderStrings(std::string_view label);

	SHALLTEAR_EDITOR_API str RenderIconColors(std::string_view background);

	SHALLTEAR_EDITOR_API str RenderAdaptiveIcon();

	SHALLTEAR_EDITOR_API str RenderAssetPack(std::string_view packageName, std::string_view module);

	SHALLTEAR_EDITOR_API bool IsColor(std::string_view value);

} // namespace Shalltear::AndroidManifest
