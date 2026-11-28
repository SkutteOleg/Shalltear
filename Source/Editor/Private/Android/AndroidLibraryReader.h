#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::AndroidLibraryReader {

	inline constexpr u64 PAGE_ALIGNMENT = 16384;

	struct Segment {
		u32 type = 0;
		u32 flags = 0;
		u64 offset = 0;
		u64 address = 0;
		u64 fileSize = 0;
		u64 memorySize = 0;
		u64 alignment = 0;
	};

	struct Library {
		u16 machine = 0;
		Vector<Segment> segments;
		Vector<str> needed;
		str soname;
		// lowercase hex of the GNU build id note
		str buildId;
		bool hasSymbolTable = false;
	};

	SHALLTEAR_EDITOR_API bool Read(std::span<const u8> bytes, Library& out, str& error);

	SHALLTEAR_EDITOR_API bool IsSystemLibrary(std::string_view name);

	SHALLTEAR_EDITOR_API void Check(std::string_view name, const Library& library, Vector<str>& problems);

} // namespace Shalltear::AndroidLibraryReader
