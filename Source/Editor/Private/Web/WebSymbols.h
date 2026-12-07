#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>
#include <unordered_map>

namespace Shalltear::WebSymbols {

	struct Frame {
		u32 function = 0;
		u64 offset = 0;
		bool hasOffset = false;
	};

	struct Location {
		str function;
		str file;
		u32 line = 0;
	};

	using SymbolMap = std::unordered_map<u32, str>;

	struct BuildSymbols {
		SymbolMap names;
		str debugFile;
		str symbolizer;
	};

	SHALLTEAR_EDITOR_API bool ParseLine(std::string_view line, Frame& out);

	SHALLTEAR_EDITOR_API void ReadSymbolMap(std::string_view text, SymbolMap& out);

	SHALLTEAR_EDITOR_API bool Symbolize(const str& symbolizer, const str& debugFile, u64 offset, Location& out, str& outError);

	SHALLTEAR_EDITOR_API bool Resolve(std::string_view line, const SymbolMap& names, const str& symbolizer, const str& debugFile, Location& out);

	SHALLTEAR_EDITOR_API str Describe(std::string_view line, const Location& location);

	SHALLTEAR_EDITOR_API str FindSymbolizer();

	// output: folder with index.html
	SHALLTEAR_EDITOR_API bool ReadBuildSymbols(const str& buildTree, const str& output, BuildSymbols& out);

} // namespace Shalltear::WebSymbols
