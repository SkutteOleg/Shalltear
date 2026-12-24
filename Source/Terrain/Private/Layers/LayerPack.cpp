#include "Layers/LayerPack.h"

#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "TerrainSettings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace Shalltear::TerrainImpl {

	namespace {

		Vec2I LevelSize(Vec2I size, u32 level) {
			return Vec2I(std::max(1, size.x >> level), std::max(1, size.y >> level));
		}

		bool IsPlain(RHI::Format format) {
			return format == RHI::Format::RGBA8Unorm || format == RHI::Format::RGBA8SRGB;
		}

		f32 ToLinear(u8 value) {
			const f32 c = static_cast<f32>(value) / 255.0f;
			return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
		}

		const f32* LinearTable() {
			static const auto table = [] {
				std::array<f32, 256> values{};
				for (u32 at = 0; at < 256; ++at) {
					values[at] = ToLinear(static_cast<u8>(at));
				}
				return values;
			}();
			return table.data();
		}

		u8 ToSRGBByte(f32 linear) {
			const f32 c = std::clamp(linear, 0.0f, 1.0f);
			const f32 encoded = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
			return static_cast<u8>(std::clamp(encoded * 255.0f + 0.5f, 0.0f, 255.0f));
		}

		bool DecodeLevel(const LayerSource& source, u32 level, Vector<u8>& out, Vec2I& outSize, str& outError) {
			outSize = LevelSize(source.size, level);
			u64 offset = 0;
			for (u32 mip = 0; mip < level; ++mip) {
				offset += RHI::FormatLevelBytes(source.format, LevelSize(source.size, mip));
			}
			const u64 bytes = RHI::FormatLevelBytes(source.format, outSize);
			if (offset + bytes > source.pixels.size()) {
				outError = "its pixels don't fill its size";
				return false;
			}
			out.resize(static_cast<size_t>(outSize.x) * outSize.y * 4);
			const std::span<const u8> level0(source.pixels.data() + offset, static_cast<size_t>(bytes));
			if (IsPlain(source.format)) {
				std::memcpy(out.data(), level0.data(), out.size());
				return true;
			}
			const TextureCodec* codec = TextureCodecs::Find(source.format);
			if (!codec || !codec->decode || !codec->decode(source.format, level0, outSize, out)) {
				outError = std::format("no decoder for its format ({})", static_cast<u32>(source.format));
				return false;
			}
			return true;
		}

		void Resample(const Vector<u8>& from, Vec2I fromSize, u32 side, Vector<u8>& out) {
			out.resize(static_cast<size_t>(side) * side * 4);
			if (fromSize.x == static_cast<i32>(side) && fromSize.y == static_cast<i32>(side)) {
				std::memcpy(out.data(), from.data(), out.size());
				return;
			}
			const f32 scaleX = static_cast<f32>(fromSize.x) / static_cast<f32>(side);
			const f32 scaleY = static_cast<f32>(fromSize.y) / static_cast<f32>(side);
			for (u32 y = 0; y < side; ++y) {
				const f32 sy = std::clamp((static_cast<f32>(y) + 0.5f) * scaleY - 0.5f, 0.0f, static_cast<f32>(fromSize.y - 1));
				const i32 y0 = static_cast<i32>(sy);
				const i32 y1 = std::min(y0 + 1, fromSize.y - 1);
				const f32 ty = sy - static_cast<f32>(y0);
				for (u32 x = 0; x < side; ++x) {
					const f32 sx = std::clamp((static_cast<f32>(x) + 0.5f) * scaleX - 0.5f, 0.0f, static_cast<f32>(fromSize.x - 1));
					const i32 x0 = static_cast<i32>(sx);
					const i32 x1 = std::min(x0 + 1, fromSize.x - 1);
					const f32 tx = sx - static_cast<f32>(x0);
					for (u32 channel = 0; channel < 4; ++channel) {
						const auto at = [&](i32 px, i32 py) { return static_cast<f32>(from[(static_cast<size_t>(py) * fromSize.x + px) * 4 + channel]); };
						const f32 top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
						const f32 bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
						out[(static_cast<size_t>(y) * side + x) * 4 + channel] = static_cast<u8>(std::clamp(top + (bottom - top) * ty + 0.5f, 0.0f, 255.0f));
					}
				}
			}
		}

		void PlainChain(const Vector<u8>& top, u32 side, u32 mips, LayerKind kind, Vector<u8>& out) {
			const f32* linear = LinearTable();
			out.assign(top.begin(), top.end());
			Vector<u8> level{GetMemoryResource(MemTag::Graphics)};
			level.assign(top.begin(), top.end());
			Vector<u8> next{GetMemoryResource(MemTag::Graphics)};
			u32 levelSide = side;
			for (u32 mip = 1; mip < mips; ++mip) {
				const u32 nextSide = std::max(levelSide / 2, 1u);
				next.resize(static_cast<size_t>(nextSide) * nextSide * 4);
				for (u32 y = 0; y < nextSide; ++y) {
					for (u32 x = 0; x < nextSide; ++x) {
						const u32 x0 = std::min(x * 2, levelSide - 1);
						const u32 x1 = std::min(x * 2 + 1, levelSide - 1);
						const u32 y0 = std::min(y * 2, levelSide - 1);
						const u32 y1 = std::min(y * 2 + 1, levelSide - 1);
						const u8* a = level.data() + (static_cast<size_t>(y0) * levelSide + x0) * 4;
						const u8* b = level.data() + (static_cast<size_t>(y0) * levelSide + x1) * 4;
						const u8* c = level.data() + (static_cast<size_t>(y1) * levelSide + x0) * 4;
						const u8* d = level.data() + (static_cast<size_t>(y1) * levelSide + x1) * 4;
						u8* to = next.data() + (static_cast<size_t>(y) * nextSide + x) * 4;
						if (kind == LayerKind::Color) {
							for (u32 channel = 0; channel < 3; ++channel) {
								to[channel] = ToSRGBByte((linear[a[channel]] + linear[b[channel]] + linear[c[channel]] + linear[d[channel]]) * 0.25f);
							}
							to[3] = static_cast<u8>((a[3] + b[3] + c[3] + d[3] + 2u) / 4u);
							continue;
						}
						if (kind == LayerKind::Normal) {
							f32 v[3];
							for (u32 axis = 0; axis < 3; ++axis) {
								v[axis] = (static_cast<f32>(a[axis]) + b[axis] + c[axis] + d[axis]) / 510.0f - 1.0f;
							}
							const f32 length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
							const f32 scale = length > 1e-6f ? 1.0f / length : 0.0f;
							for (u32 axis = 0; axis < 3; ++axis) {
								to[axis] = static_cast<u8>(std::clamp(v[axis] * scale * 127.5f + 127.5f, 0.0f, 255.0f) + 0.5f);
							}
							to[3] = 255;
							continue;
						}
						for (u32 channel = 0; channel < 4; ++channel) {
							to[channel] = static_cast<u8>((a[channel] + b[channel] + c[channel] + d[channel] + 2u) / 4u);
						}
					}
				}
				out.insert(out.end(), next.begin(), next.end());
				std::swap(level, next);
				levelSide = nextSide;
			}
		}

		TexelMeaning MeaningOf(LayerKind kind) {
			switch (kind) {
			case LayerKind::Color:
				return TexelMeaning::sRGBColor;
			case LayerKind::Normal:
				return TexelMeaning::Normal;
			default:
				return TexelMeaning::Linear;
			}
		}

		// must match TerrainLayers.hlsli
		void Constant(LayerKind kind, u32 side, Vector<u8>& out) {
			u8 texel[4] = {255, 255, 255, 255};
			if (kind == LayerKind::Normal) {
				texel[0] = 128;
				texel[1] = 128;
			} else if (kind == LayerKind::Mask) {
				texel[2] = 128;
			}
			out.resize(static_cast<size_t>(side) * side * 4);
			for (size_t at = 0; at < out.size(); at += 4) {
				std::memcpy(out.data() + at, texel, 4);
			}
		}

		bool CopyMatching(const LayerSource& source, RHI::Format format, u32 side, u32 mips, Vector<u8>& out) {
			if (!source.present || source.format != format || source.size.x != source.size.y || source.size.x < static_cast<i32>(side)) {
				return false;
			}
			u32 skip = 0;
			while ((static_cast<u32>(source.size.x) >> skip) > side) {
				++skip;
			}
			if ((static_cast<u32>(source.size.x) >> skip) != side || source.mips < skip + mips) {
				return false;
			}
			const u64 start = LayerMipOffset(format, static_cast<u32>(source.size.x), skip);
			const u64 end = LayerMipOffset(format, static_cast<u32>(source.size.x), skip + mips);
			if (end > source.pixels.size()) {
				return false;
			}
			out.assign(source.pixels.begin() + static_cast<std::ptrdiff_t>(start), source.pixels.begin() + static_cast<std::ptrdiff_t>(end));
			return true;
		}

		Vec4 AverageOf(const Vector<u8>& texels, bool linear) {
			f64 sums[4] = {};
			const size_t count = texels.size() / 4;
			for (size_t at = 0; at < count; ++at) {
				for (u32 channel = 0; channel < 4; ++channel) {
					const u8 value = texels[at * 4 + channel];
					sums[channel] += linear && channel < 3 ? ToLinear(value) : static_cast<f64>(value) / 255.0;
				}
			}
			const f64 scale = count > 0 ? 1.0 / static_cast<f64>(count) : 0.0;
			return Vec4(static_cast<f32>(sums[0] * scale), static_cast<f32>(sums[1] * scale), static_cast<f32>(sums[2] * scale), static_cast<f32>(sums[3] * scale));
		}

		const char* NameOf(LayerKind kind) {
			switch (kind) {
			case LayerKind::Color:
				return "color";
			case LayerKind::Normal:
				return "normal";
			default:
				return "mask";
			}
		}

	} // anonymous namespace

	LayerFormats DesktopLayerFormats() {
		LayerFormats formats;
		formats.kinds[0] = RHI::Format::BC7SRGB;
		formats.kinds[1] = RHI::Format::BC5Unorm;
		formats.kinds[2] = RHI::Format::BC7Unorm;
		return formats;
	}

	LayerFormats MobileLayerFormats() {
		LayerFormats formats;
		formats.kinds[0] = RHI::Format::ASTC4x4SRGB;
		formats.kinds[1] = RHI::Format::ASTC4x4Unorm;
		formats.kinds[2] = RHI::Format::ASTC4x4Unorm;
		return formats;
	}

	LayerFormats PlainLayerFormats() {
		return LayerFormats{};
	}

	LayerFormats LayerFormatsFor(RHI::Format colorFormat) {
		if (RHI::IsASTC(colorFormat)) {
			return MobileLayerFormats();
		}
		if (RHI::IsBlockCompressed(colorFormat)) {
			return DesktopLayerFormats();
		}
		return PlainLayerFormats();
	}

	u64 LayerMipOffset(RHI::Format format, u32 side, u32 mip) {
		u64 offset = 0;
		for (u32 level = 0; level < mip; ++level) {
			offset += RHI::FormatLevelBytes(format, LevelSize(Vec2I(static_cast<i32>(side), static_cast<i32>(side)), level));
		}
		return offset;
	}

	u32 LayerMipCount(u32 side) {
		u32 mips = 1;
		while ((side >> mips) > 0) {
			++mips;
		}
		return mips;
	}

	u32 LayerSideFor(bool mobile) {
		const TerrainSettings& settings = GetSettings();
		const u32 wanted = std::clamp(mobile ? settings.mobileLayerTextureSize : settings.layerTextureSize, 64u, 4096u);
		u32 side = 1;
		while (side * 2 <= wanted) {
			side *= 2;
		}
		return side;
	}

	void GatherLayerInputs(const TerrainLayer& layer, LayerInputs& out) {
		const TextureAsset* textures[3] = {layer.color.Get(), layer.normal.Get(), layer.mask.Get()};
		GatherTextureInputs(textures, layer.metallic, layer.smoothness, out);
	}

	void GatherTextureInputs(const TextureAsset* const textures[3], f32 metallic, f32 smoothness, LayerInputs& out) {
		for (u32 kind = 0; kind < 3; ++kind) {
			LayerSource& source = out.kinds[kind];
			const TextureAsset* texture = textures[kind];
			source.present = texture && texture->slices == 1 && !texture->isCube && !texture->pixels.empty();
			if (!source.present) {
				source.pixels.clear();
				continue;
			}
			source.format = texture->format;
			source.size = texture->size;
			source.mips = texture->storedMipLevels;
			source.pixels.assign(texture->pixels.begin(), texture->pixels.end());
		}
		out.metallic = metallic;
		out.smoothness = smoothness;
	}

	bool BuildLayerPack(const LayerInputs& inputs, u32 side, const LayerFormats& formats, LayerPack& out, str& outError) {
		out.side = side;
		out.mips = LayerMipCount(side);
		out.formats = formats;
		out.average = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
		out.missing = 0;
		Vector<u8> decoded{GetMemoryResource(MemTag::Graphics)};
		Vector<u8> top{GetMemoryResource(MemTag::Graphics)};
		for (u32 index = 0; index < static_cast<u32>(LayerKind::Count); ++index) {
			const LayerKind kind = static_cast<LayerKind>(index);
			const LayerSource& source = inputs.kinds[index];
			const RHI::Format format = formats.Of(kind);
			const bool averaged = kind == LayerKind::Color || kind == LayerKind::Mask;
			if (CopyMatching(source, format, side, out.mips, out.kinds[index])) {
				Vec2I size{};
				str error;
				if (averaged && DecodeLevel(source, source.mips - 1, decoded, size, error)) {
					const Vec4 average = AverageOf(decoded, kind == LayerKind::Color);
					out.average = kind == LayerKind::Color ? Vec4(average.x, average.y, average.z, out.average.w)
														   : Vec4(out.average.x, out.average.y, out.average.z, average.w);
				}
				continue;
			}
			if (source.present) {
				u32 level = 0;
				while (level + 1 < source.mips && LevelSize(source.size, level + 1).x >= static_cast<i32>(side) &&
					   LevelSize(source.size, level + 1).y >= static_cast<i32>(side)) {
					++level;
				}
				Vec2I size{};
				str error;
				if (!DecodeLevel(source, level, decoded, size, error)) {
					outError = std::format("its {} texture can't be read: {}", NameOf(kind), error);
					return false;
				}
				Resample(decoded, size, side, top);
			} else {
				Constant(kind, side, top);
				out.missing |= static_cast<u8>(1u << index);
			}
			if (averaged) {
				const Vec4 average = AverageOf(top, kind == LayerKind::Color);
				out.average = kind == LayerKind::Color ? Vec4(average.x, average.y, average.z, out.average.w)
													   : Vec4(out.average.x, out.average.y, out.average.z, average.w);
			}
			if (IsPlain(format)) {
				PlainChain(top, side, out.mips, kind, out.kinds[index]);
				continue;
			}
			const TextureCodec* codec = TextureCodecs::Find(format);
			if (!codec || !codec->encode) {
				outError = std::format("no encoder for its {} texture's format ({})", NameOf(kind), static_cast<u32>(format));
				return false;
			}
			TextureEncodeInput input;
			input.texels = top;
			input.texelFormat = RHI::Format::RGBA8Unorm;
			input.size = Vec2I(static_cast<i32>(side), static_cast<i32>(side));
			input.mipLevels = out.mips;
			input.suppliedLevels = 1;
			input.meaning = MeaningOf(kind);
			if (!codec->encode(format, input, out.kinds[index])) {
				outError = std::format("its {} texture didn't encode", NameOf(kind));
				return false;
			}
		}
		return true;
	}

} // namespace Shalltear::TerrainImpl
