#include "Platform/Library.h"

#include <cstdint>

namespace Shalltear::Platform {

	namespace {

		const char EXECUTABLE_IMAGE = 0;

	} // anonymous namespace

	void* OpenLibrary(const str&, str* outError) {
		if (outError) {
			*outError = "modules can't be loaded on this platform";
		}
		return nullptr;
	}

	void CloseLibrary(void*) {
	}

	bool ClaimLibraryFile(const str&) {
		return false;
	}

	void ReleaseLibraryFile(const str&) {
	}

	void* FindSymbol(const void*, const char*) {
		return nullptr;
	}

	void* GetExecutableImage() {
		return const_cast<char*>(&EXECUTABLE_IMAGE);
	}

	void* ImageBaseOf(const void* address) {
		return address ? GetExecutableImage() : nullptr;
	}

	ImageSpan GetImageSpan(const void* imageBase) {
		if (imageBase != &EXECUTABLE_IMAGE) {
			return {};
		}
		return {reinterpret_cast<const u8*>(std::uintptr_t{1}), reinterpret_cast<const u8*>(UINTPTR_MAX)};
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".wasm";
	}

	str GetSystemLibraryFileName(std::string_view stem) {
		return str(stem) + ".wasm";
	}

	std::string_view GetDebugSymbolsSuffix() {
		return {};
	}

} // namespace Shalltear::Platform
