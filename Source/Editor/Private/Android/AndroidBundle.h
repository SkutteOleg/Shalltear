#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidBundle {

	inline constexpr std::string_view BaseModule = "base";
	inline constexpr std::string_view ContentModule = "content";
	inline constexpr std::string_view SymbolsNamespace = "com.android.tools.build.debugsymbols";

	struct SymbolFile {
		str abi;
		str library;
		str source;
	};

	SHALLTEAR_EDITOR_API str RenderConfig();

	// <symbols>/<abi>/*.so (unstripped copies saved by the stage step)
	SHALLTEAR_EDITOR_API void CollectSymbols(const str& symbolsFolder, std::string_view abi, Vector<SymbolFile>& out);

	// <abi>/<library>.dbg entries
	SHALLTEAR_EDITOR_API bool WriteSymbolsZip(std::span<const SymbolFile> symbols, const str& output, str& error);

	SHALLTEAR_EDITOR_API str MakeBuildBundleCommand(const AndroidTools& tools, std::span<const str> modules, const str& config,
													std::span<const SymbolFile> symbols, const str& output);

	SHALLTEAR_EDITOR_API str MakeValidateCommand(const AndroidTools& tools, const str& bundle);

	SHALLTEAR_EDITOR_API str MakeDumpConfigCommand(const AndroidTools& tools, const str& bundle);

	struct ApkSetDesc {
		str bundle;
		str output;
		// universal, or empty for the connected device
		str mode;
		str serial;
		bool localTesting = false;
	};

	// signed with this machine's debug key, never a user's
	SHALLTEAR_EDITOR_API str MakeBuildApksCommand(const AndroidTools& tools, const ApkSetDesc& desc, const AndroidSigning::Key& debugKey);

	SHALLTEAR_EDITOR_API str MakeInstallApksCommand(const AndroidTools& tools, const str& apkSet, std::string_view serial);

	// compressed bytes of a module's entries
	SHALLTEAR_EDITOR_API bool MeasureModule(const str& bundle, std::string_view module, u64& outBytes, str& error);

	SHALLTEAR_EDITOR_API bool ExtractEntry(const str& archive, std::string_view entry, const str& output, str& error);

	SHALLTEAR_EDITOR_API bool ReadEntry(const str& archive, std::string_view entry, Vector<u8>& out, str& error);

} // namespace Shalltear::AndroidBundle
