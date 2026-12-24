#include "Graphics/ImageDecoding.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>

#define STBI_NO_STDIO
#include "Graphics/stb_image.h"

namespace Shalltear::ImageDecoding {

	namespace {

		constexpr u8 PNG_SIGNATURE[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

	} // anonymous namespace

	bool DecodePNG(std::span<const u8> file, ImageEncoding::ImagePixels format, Vector<u8>& outPixels, Vec2I& outSize) {
		const u32 pixelBytes = format == ImageEncoding::ImagePixels::RGBA8 ? 4u : format == ImageEncoding::ImagePixels::Gray16 ? 2u
																															   : 1u;
		if (file.size() < std::size(PNG_SIGNATURE) || !std::equal(std::begin(PNG_SIGNATURE), std::end(PNG_SIGNATURE), file.begin()) ||
			file.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
			return false;
		}
		const int channels = format == ImageEncoding::ImagePixels::RGBA8 ? 4 : 1;
		int width = 0;
		int height = 0;
		int stored = 0;
		void* decoded = format == ImageEncoding::ImagePixels::Gray16 ? static_cast<void*>(stbi_load_16_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &stored, channels))
																	 : static_cast<void*>(stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &stored, channels));
		if (!decoded) {
			return false;
		}
		const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * pixelBytes;
		outPixels.resize(bytes);
		std::memcpy(outPixels.data(), decoded, bytes);
		stbi_image_free(decoded);
		outSize = Vec2I(width, height);
		return true;
	}

} // namespace Shalltear::ImageDecoding
