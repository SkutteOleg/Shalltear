#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidSteps {

	inline constexpr std::string_view PlayerLibrary = "libShalltearPlayer.so";
	inline constexpr std::string_view ValidationLibrary = "libVkLayer_khronos_validation.so";
	// must match GetPlayerLibraryName in AndroidPlayerLibrary.cpp
	inline constexpr std::string_view ScriptLibrary = "libGameScripts.so";
	inline constexpr std::string_view ScriptNotices = "THIRD-PARTY-NOTICES-DotNet.txt";
	inline constexpr std::string_view PackageEntry = "assets/Data/Content.slpak";
	inline constexpr u32 LIBRARY_ALIGNMENT = 16384;
	inline constexpr u32 ENTRY_ALIGNMENT = 4;

	struct StagedFile {
		str source;
		str entry;
		u32 alignment = ENTRY_ALIGNMENT;
	};

	void Register();

	SHALLTEAR_EDITOR_API void CollectDexFiles(const str& dexFolder, std::span<const str> packageBinaryNames, Vector<StagedFile>& out);

	SHALLTEAR_EDITOR_API void CollectPackageEntries(const str& linkedFolder, const str& stagedTree, Vector<StagedFile>& out);

	// a bundle module: manifest/AndroidManifest.xml, resources.pb, res/, dex/, lib/, assets/
	SHALLTEAR_EDITOR_API void CollectModuleEntries(const str& linkedFolder, const str& stagedTree, bool withContent, Vector<StagedFile>& out);

	// the content asset pack: its manifest and the cooked package
	SHALLTEAR_EDITOR_API void CollectPackEntries(const str& linkedFolder, const str& stagedTree, Vector<StagedFile>& out);

	SHALLTEAR_EDITOR_API bool CheckPackageSize(u64 bytes, str& error);

	SHALLTEAR_EDITOR_API void VerifyPackage(const str& packagePath, std::string_view abi, Vector<str>& problems);

	SHALLTEAR_EDITOR_API void VerifyBundle(const str& bundlePath, std::string_view abi, bool splitContent, Vector<str>& problems);

	SHALLTEAR_EDITOR_API str DescribeOverLimit(std::string_view what, u64 bytes, u32 limitMegabytes);

} // namespace Shalltear::AndroidSteps
