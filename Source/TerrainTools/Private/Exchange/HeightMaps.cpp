#include "Exchange/HeightMaps.h"

#include "Shalltear/Core/Graphics/ImageEncoding.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>

namespace Shalltear::TerrainTools {

	namespace {

		constexpr f64 MOST = 65535.0;

		size_t SourceRow(u32 row, u32 height, bool flip) {
			return flip ? static_cast<size_t>(height - 1 - row) : static_cast<size_t>(row);
		}

		f32 CatmullRom(f32 p0, f32 p1, f32 p2, f32 p3, f32 t) {
			return p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
		}

		f32 SourceAt(u32 out, u32 outCount, u32 inCount) {
			return outCount <= 1 || inCount <= 1 ? 0.0f : static_cast<f32>(static_cast<f64>(out) * (inCount - 1) / (outCount - 1));
		}

		template <typename T>
		void Resample(std::span<const T> in, u32 inWidth, u32 inHeight, u32 channels, u32 width, u32 height, f32 most, Vector<T>& out) {
			out.resize(static_cast<size_t>(width) * height * channels);
			if (in.empty() || inWidth == 0 || inHeight == 0) {
				std::fill(out.begin(), out.end(), T{});
				return;
			}
			const auto at = [&](i32 x, i32 z, u32 channel) {
				x = std::clamp(x, 0, static_cast<i32>(inWidth) - 1);
				z = std::clamp(z, 0, static_cast<i32>(inHeight) - 1);
				return static_cast<f32>(in[(static_cast<size_t>(z) * inWidth + static_cast<size_t>(x)) * channels + channel]);
			};
			for (u32 z = 0; z < height; ++z) {
				const f32 sz = SourceAt(z, height, inHeight);
				const i32 z1 = static_cast<i32>(std::floor(sz));
				const f32 tz = sz - static_cast<f32>(z1);
				for (u32 x = 0; x < width; ++x) {
					const f32 sx = SourceAt(x, width, inWidth);
					const i32 x1 = static_cast<i32>(std::floor(sx));
					const f32 tx = sx - static_cast<f32>(x1);
					for (u32 channel = 0; channel < channels; ++channel) {
						f32 rows[4];
						for (i32 row = 0; row < 4; ++row) {
							const i32 sourceZ = z1 - 1 + row;
							rows[row] = CatmullRom(at(x1 - 1, sourceZ, channel), at(x1, sourceZ, channel), at(x1 + 1, sourceZ, channel), at(x1 + 2, sourceZ, channel), tx);
						}
						const f32 value = std::clamp(CatmullRom(rows[0], rows[1], rows[2], rows[3], tz), 0.0f, most);
						out[(static_cast<size_t>(z) * width + x) * channels + channel] = static_cast<T>(std::lround(value));
					}
				}
			}
		}

		bool ParseNumber(std::string_view text, i32& out) {
			if (text.empty()) {
				return false;
			}
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
			return error == std::errc{} && end == text.data() + text.size();
		}

		bool SameText(std::string_view a, std::string_view b) {
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char left, char right) {
					   return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
				   });
		}

		size_t LeadingNumber(std::string_view text) {
			size_t at = !text.empty() && text[0] == '-' ? 1 : 0;
			while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at]))) {
				++at;
			}
			return at;
		}

	} // anonymous namespace

	u32 SquareRawSide(u64 fileBytes, u32 headerBytes, u32 bits) {
		const u64 sampleBytes = bits == 8 ? 1u : 2u;
		if ((bits != 8 && bits != 16) || fileBytes <= headerBytes || (fileBytes - headerBytes) % sampleBytes != 0) {
			return 0;
		}
		const u64 samples = (fileBytes - headerBytes) / sampleBytes;
		const u64 side = static_cast<u64>(std::llround(std::sqrt(static_cast<f64>(samples))));
		return side * side == samples && side <= 0xFFFFFFFFull ? static_cast<u32>(side) : 0u;
	}

	bool DecodeRawHeights(std::span<const u8> file, const RawLayout& layout, HeightImage& out, str& outError) {
		if (layout.bits != 8 && layout.bits != 16) {
			outError = std::format("a RAW file of {} bits per sample (8/16 supported)", layout.bits);
			return false;
		}
		const size_t sampleBytes = layout.bits / 8;
		const size_t needed = static_cast<size_t>(layout.headerBytes) + static_cast<size_t>(layout.width) * layout.height * sampleBytes;
		if (layout.width == 0 || layout.height == 0 || file.size() < needed) {
			outError = std::format("the file has {} bytes, {} by {} samples after {} header bytes need {}", file.size(), layout.width, layout.height,
								   layout.headerBytes, needed);
			return false;
		}
		out.width = layout.width;
		out.height = layout.height;
		out.samples.resize(static_cast<size_t>(layout.width) * layout.height);
		const u8* data = file.data() + layout.headerBytes;
		for (u32 row = 0; row < layout.height; ++row) {
			const u8* from = data + SourceRow(row, layout.height, layout.flip) * layout.width * sampleBytes;
			u16* to = out.samples.data() + static_cast<size_t>(row) * layout.width;
			for (u32 x = 0; x < layout.width; ++x) {
				if (layout.bits == 8) {
					to[x] = static_cast<u16>(from[x] * 257u);
				} else {
					const u8 first = from[x * 2];
					const u8 second = from[x * 2 + 1];
					to[x] = layout.order == ByteOrder::Little ? static_cast<u16>(first | (second << 8)) : static_cast<u16>((first << 8) | second);
				}
			}
		}
		return true;
	}

	void EncodeRawHeights(const HeightImage& image, ByteOrder order, bool flip, Vector<u8>& out) {
		out.resize(static_cast<size_t>(image.width) * image.height * 2);
		for (u32 row = 0; row < image.height; ++row) {
			const u16* from = image.samples.data() + SourceRow(row, image.height, flip) * image.width;
			u8* to = out.data() + static_cast<size_t>(row) * image.width * 2;
			for (u32 x = 0; x < image.width; ++x) {
				const u8 low = static_cast<u8>(from[x]);
				const u8 high = static_cast<u8>(from[x] >> 8);
				to[x * 2] = order == ByteOrder::Little ? low : high;
				to[x * 2 + 1] = order == ByteOrder::Little ? high : low;
			}
		}
	}

	bool DecodePNGHeights(std::span<const u8> file, bool flip, HeightImage& out, str& outError) {
		Vector<u8> pixels{GetMemoryResource(MemTag::Editor)};
		Vec2I size;
		if (!ImageEncoding::DecodePNG(file, ImageEncoding::ImagePixels::Gray16, pixels, size) || size.x <= 0 || size.y <= 0) {
			outError = "the file isn't a readable PNG";
			return false;
		}
		out.width = static_cast<u32>(size.x);
		out.height = static_cast<u32>(size.y);
		out.samples.resize(static_cast<size_t>(out.width) * out.height);
		for (u32 row = 0; row < out.height; ++row) {
			std::memcpy(out.samples.data() + static_cast<size_t>(row) * out.width, pixels.data() + SourceRow(row, out.height, flip) * out.width * 2,
						static_cast<size_t>(out.width) * 2);
		}
		return true;
	}

	bool EncodePNGHeights(const HeightImage& image, bool flip, Vector<u8>& out) {
		Vector<u8> pixels{GetMemoryResource(MemTag::Editor)};
		pixels.resize(static_cast<size_t>(image.width) * image.height * 2);
		for (u32 row = 0; row < image.height; ++row) {
			std::memcpy(pixels.data() + static_cast<size_t>(row) * image.width * 2, image.samples.data() + SourceRow(row, image.height, flip) * image.width,
						static_cast<size_t>(image.width) * 2);
		}
		return ImageEncoding::EncodePNG(pixels, Vec2I(static_cast<i32>(image.width), static_cast<i32>(image.height)), ImageEncoding::ImagePixels::Gray16, out);
	}

	void ResampleHeights(const HeightImage& in, u32 width, u32 height, HeightImage& out) {
		HeightImage result;
		result.width = width;
		result.height = height;
		Resample<u16>(in.samples, in.width, in.height, 1, width, height, static_cast<f32>(MOST), result.samples);
		out = std::move(result);
	}

	HeightRange TerrainRange(const TerrainImpl::TerrainGrid& grid) {
		return HeightRange{grid.heightBase, static_cast<f32>(grid.heightBase + MOST * grid.heightStep)};
	}

	void MapToTerrain(const HeightImage& file, const HeightRange& range, const TerrainImpl::TerrainGrid& grid, HeightImage& out, u64& outClamped) {
		HeightImage result;
		result.width = file.width;
		result.height = file.height;
		result.samples.resize(file.samples.size());
		outClamped = 0;
		const f64 span = static_cast<f64>(range.fullMeters) - range.zeroMeters;
		for (size_t at = 0; at < file.samples.size(); ++at) {
			const f64 meters = range.zeroMeters + file.samples[at] / MOST * span;
			const f64 steps = std::round((meters - grid.heightBase) / grid.heightStep);
			outClamped += steps < 0.0 || steps > MOST ? 1u : 0u;
			result.samples[at] = static_cast<u16>(std::clamp(steps, 0.0, MOST));
		}
		out = std::move(result);
	}

	void MapFromTerrain(const HeightImage& terrain, const TerrainImpl::TerrainGrid& grid, const HeightRange& range, HeightImage& out, u64& outClamped) {
		HeightImage result;
		result.width = terrain.width;
		result.height = terrain.height;
		result.samples.resize(terrain.samples.size());
		outClamped = 0;
		const f64 span = static_cast<f64>(range.fullMeters) - range.zeroMeters;
		for (size_t at = 0; at < terrain.samples.size(); ++at) {
			const f64 meters = grid.heightBase + static_cast<f64>(terrain.samples[at]) * grid.heightStep;
			const f64 value = span != 0.0 ? std::round((meters - range.zeroMeters) / span * MOST) : 0.0;
			outClamped += value < 0.0 || value > MOST ? 1u : 0u;
			result.samples[at] = static_cast<u16>(std::clamp(value, 0.0, MOST));
		}
		out = std::move(result);
	}

	bool DecodePNGWeights(std::span<const u8> file, u32 channels, bool flip, WeightImage& out, str& outError) {
		if (channels != 1 && channels != 4) {
			outError = std::format("{} layers in 1 image (1 or 4 supported)", channels);
			return false;
		}
		Vector<u8> pixels{GetMemoryResource(MemTag::Editor)};
		Vec2I size;
		const ImageEncoding::ImagePixels format = channels == 1 ? ImageEncoding::ImagePixels::Gray8 : ImageEncoding::ImagePixels::RGBA8;
		if (!ImageEncoding::DecodePNG(file, format, pixels, size) || size.x <= 0 || size.y <= 0) {
			outError = "the file isn't a readable PNG";
			return false;
		}
		out.width = static_cast<u32>(size.x);
		out.height = static_cast<u32>(size.y);
		out.channels = channels;
		out.values.resize(pixels.size());
		const size_t stride = static_cast<size_t>(out.width) * channels;
		for (u32 row = 0; row < out.height; ++row) {
			std::memcpy(out.values.data() + row * stride, pixels.data() + SourceRow(row, out.height, flip) * stride, stride);
		}
		return true;
	}

	bool EncodePNGWeights(const WeightImage& image, bool flip, Vector<u8>& out) {
		if (image.channels != 1 && image.channels != 4) {
			return false;
		}
		Vector<u8> pixels{GetMemoryResource(MemTag::Editor)};
		pixels.resize(image.values.size());
		const size_t stride = static_cast<size_t>(image.width) * image.channels;
		for (u32 row = 0; row < image.height; ++row) {
			std::memcpy(pixels.data() + row * stride, image.values.data() + SourceRow(row, image.height, flip) * stride, stride);
		}
		const ImageEncoding::ImagePixels format = image.channels == 1 ? ImageEncoding::ImagePixels::Gray8 : ImageEncoding::ImagePixels::RGBA8;
		return ImageEncoding::EncodePNG(pixels, Vec2I(static_cast<i32>(image.width), static_cast<i32>(image.height)), format, out);
	}

	void ResampleWeights(const WeightImage& in, u32 width, u32 height, WeightImage& out) {
		WeightImage result;
		result.width = width;
		result.height = height;
		result.channels = in.channels;
		Resample<u8>(in.values, in.width, in.height, in.channels, width, height, 255.0f, result.values);
		out = std::move(result);
	}

	str PatternFileName(std::string_view pattern, i32 x, i32 z) {
		str name(pattern);
		if (const size_t at = name.find("{x}"); at != str::npos) {
			name.replace(at, 3, std::to_string(x));
		}
		if (const size_t at = name.find("{z}"); at != str::npos) {
			name.replace(at, 3, std::to_string(z));
		}
		return name;
	}

	bool MatchPatternFileName(std::string_view pattern, std::string_view name, i32& outX, i32& outZ) {
		const size_t xAt = pattern.find("{x}");
		const size_t zAt = pattern.find("{z}");
		if (xAt == std::string_view::npos || zAt == std::string_view::npos || pattern.find("{x}", xAt + 3) != std::string_view::npos ||
			pattern.find("{z}", zAt + 3) != std::string_view::npos) {
			return false;
		}
		const bool xFirst = xAt < zAt;
		const size_t first = std::min(xAt, zAt);
		const size_t second = std::max(xAt, zAt);
		const std::string_view head = pattern.substr(0, first);
		const std::string_view middle = pattern.substr(first + 3, second - first - 3);
		const std::string_view tail = pattern.substr(second + 3);
		if (name.size() < head.size() + middle.size() + tail.size() || !SameText(name.substr(0, head.size()), head) ||
			!SameText(name.substr(name.size() - tail.size()), tail)) {
			return false;
		}
		const std::string_view numbers = name.substr(head.size(), name.size() - head.size() - tail.size());
		const size_t firstLength = LeadingNumber(numbers);
		if (numbers.size() < firstLength + middle.size() || !SameText(numbers.substr(firstLength, middle.size()), middle)) {
			return false;
		}
		i32 a = 0;
		i32 b = 0;
		if (!ParseNumber(numbers.substr(0, firstLength), a) || !ParseNumber(numbers.substr(firstLength + middle.size()), b)) {
			return false;
		}
		outX = xFirst ? a : b;
		outZ = xFirst ? b : a;
		return true;
	}

} // namespace Shalltear::TerrainTools
