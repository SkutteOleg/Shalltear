#include "UI/FontPNG.h"

#include "Shalltear/Core/Memory.h"

#include <cstring>
#include <limits>

namespace {

	void* FontPNGMalloc(size_t size) {
		return size ? Shalltear::Allocate(size, Shalltear::MemTag::UI) : nullptr;
	}

	void FontPNGFree(void* p) {
		Shalltear::Free(p);
	}

	void* FontPNGReallocSized(void* p, size_t oldSize, size_t newSize) {
		if (!p) {
			return FontPNGMalloc(newSize);
		}
		if (newSize == 0) {
			FontPNGFree(p);
			return nullptr;
		}
		void* replacement = FontPNGMalloc(newSize);
		if (replacement) {
			std::memcpy(replacement, p, oldSize < newSize ? oldSize : newSize);
		}
		FontPNGFree(p);
		return replacement;
	}

} // anonymous namespace

#define STBI_MALLOC(size) FontPNGMalloc(size)
#define STBI_REALLOC_SIZED(p, oldSize, newSize) FontPNGReallocSized(p, oldSize, newSize)
#define STBI_FREE(p) FontPNGFree(p)
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS Shalltear::UI::MAX_FONT_PNG_SIDE
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif

#include "Graphics/stb_image.h"

#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace Shalltear::UI {

	bool DecodeFontPNG(std::span<const u8> file, Vector<u8>& outRGBA, Vec2I& outSize) {
		if (file.empty() || file.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
			return false;
		}
		int width = 0;
		int height = 0;
		int stored = 0;
		stbi_uc* decoded = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &stored, 4);
		if (!decoded) {
			return false;
		}
		const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
		outRGBA.resize(bytes);
		std::memcpy(outRGBA.data(), decoded, bytes);
		stbi_image_free(decoded);
		outSize = Vec2I(width, height);
		return true;
	}

} // namespace Shalltear::UI
