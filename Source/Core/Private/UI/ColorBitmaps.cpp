#include "UI/ColorBitmaps.h"

#include "UI/FontPNG.h"
#include "UI/OpenTypeTables.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::UI {

	namespace {

		using OpenType::Reader;
		using OpenType::Tag;

		constexpr u32 MAX_DUPES = 4;

		struct Tap {
			i32 index = 0;
			f32 weight = 0.0f;
		};

		// spans[o] = (first tap, tap count)
		void AxisTaps(i32 sourceSize, i32 outSize, Vector<Tap>& taps, Vector<Vec2I>& spans) {
			taps.clear();
			spans.assign(static_cast<size_t>(outSize), Vec2I(0, 0));
			const f32 ratio = static_cast<f32>(sourceSize) / static_cast<f32>(outSize);
			for (i32 o = 0; o < outSize; ++o) {
				const i32 first = static_cast<i32>(taps.size());
				if (ratio > 1.0f) {
					const f32 from = static_cast<f32>(o) * ratio;
					const f32 to = from + ratio;
					for (i32 s = static_cast<i32>(std::floor(from)); s < static_cast<i32>(std::ceil(to)) && s < sourceSize; ++s) {
						const f32 covered = std::min(to, static_cast<f32>(s + 1)) - std::max(from, static_cast<f32>(s));
						if (covered > 0.0f) {
							taps.push_back({s, covered / ratio});
						}
					}
				} else {
					const f32 center = (static_cast<f32>(o) + 0.5f) * ratio - 0.5f;
					const f32 floor = std::floor(center);
					const f32 t = center - floor;
					const i32 low = std::clamp(static_cast<i32>(floor), 0, sourceSize - 1);
					const i32 high = std::clamp(static_cast<i32>(floor) + 1, 0, sourceSize - 1);
					taps.push_back({low, 1.0f - t});
					taps.push_back({high, t});
				}
				spans[static_cast<size_t>(o)] = Vec2I(first, static_cast<i32>(taps.size()) - first);
			}
		}

	} // anonymous namespace

	void ColorBitmapTables::Load(std::span<const u8> cblc, std::span<const u8> cbdt, std::span<const u8> sbix, u32 glyphCount) {
		_cblc = cblc;
		_cbdt = cbdt;
		_sbix = sbix;
		_glyphCount = glyphCount;
		_strikes.clear();
		Reader locations{cblc};
		const u16 version = locations.U16(0);
		if (!cbdt.empty() && (version == 2 || version == 3)) {
			const u32 sizes = locations.U32(4);
			for (u32 i = 0; i < sizes && locations.Fits(8 + static_cast<u64>(i) * 48, 48); ++i) {
				const u64 record = 8 + static_cast<u64>(i) * 48;
				if (locations.U8(record + 46) == 32) {
					_strikes.push_back({locations.U8(record + 45), record});
				}
			}
		} else {
			Reader images{sbix};
			if (images.U16(0) == 1 && glyphCount > 0) {
				const u32 count = images.U32(4);
				for (u32 i = 0; i < count && images.Fits(8 + static_cast<u64>(i) * 4, 4); ++i) {
					const u32 strike = images.U32(8 + static_cast<u64>(i) * 4);
					const u16 ppem = images.U16(strike);
					if (images.ok && ppem > 0 && images.Fits(strike, 4 + (static_cast<u64>(glyphCount) + 1) * 4)) {
						_strikes.push_back({ppem, strike});
					}
				}
			}
		}
		std::sort(_strikes.begin(), _strikes.end(), [](const Strike& a, const Strike& b) { return a.ppem < b.ppem; });
	}

	u16 ColorBitmapTables::PickPpem(u16 sizePx) const {
		for (const Strike& strike : _strikes) {
			if (strike.ppem >= sizePx) {
				return strike.ppem;
			}
		}
		return _strikes.empty() ? u16{0} : _strikes.back().ppem;
	}

	bool ColorBitmapTables::HasGlyph(u32 glyph) const {
		std::span<const u8> png;
		ColorBitmap metrics;
		for (const Strike& strike : _strikes) {
			if (FindImage(strike, glyph, png, metrics)) {
				return true;
			}
		}
		return false;
	}

	bool ColorBitmapTables::FindImage(const Strike& strike, u32 glyph, std::span<const u8>& png, ColorBitmap& metrics) const {
		if (!_cbdt.empty()) {
			Reader locations{_cblc};
			const u64 list = locations.U32(strike.offset);
			const u32 subtables = locations.U32(strike.offset + 8);
			if (glyph < locations.U16(strike.offset + 40) || glyph > locations.U16(strike.offset + 42) || !locations.ok) {
				return false;
			}
			for (u32 i = 0; i < subtables && locations.ok; ++i) {
				const u64 record = list + static_cast<u64>(i) * 8;
				const u16 first = locations.U16(record);
				const u16 last = locations.U16(record + 2);
				if (glyph < first || glyph > last) {
					continue;
				}
				const u64 header = list + locations.U32(record + 4);
				const u16 indexFormat = locations.U16(header);
				const u16 imageFormat = locations.U16(header + 2);
				const u64 imageData = locations.U32(header + 4);
				const u32 k = glyph - first;
				u64 start = 0;
				u64 end = 0;
				u64 bigMetrics = 0;
				if (indexFormat == 1) {
					start = imageData + locations.U32(header + 8 + static_cast<u64>(k) * 4);
					end = imageData + locations.U32(header + 12 + static_cast<u64>(k) * 4);
				} else if (indexFormat == 3) {
					start = imageData + locations.U16(header + 8 + static_cast<u64>(k) * 2);
					end = imageData + locations.U16(header + 10 + static_cast<u64>(k) * 2);
				} else if (indexFormat == 2) {
					const u32 size = locations.U32(header + 8);
					bigMetrics = header + 12;
					start = imageData + static_cast<u64>(k) * size;
					end = start + size;
				} else if (indexFormat == 4) {
					const u32 count = locations.U32(header + 8);
					bool found = false;
					for (u32 j = 0; j < count && locations.ok && !found; ++j) {
						if (locations.U16(header + 12 + static_cast<u64>(j) * 4) == glyph) {
							start = imageData + locations.U16(header + 14 + static_cast<u64>(j) * 4);
							end = imageData + locations.U16(header + 18 + static_cast<u64>(j) * 4);
							found = true;
						}
					}
					if (!found) {
						return false;
					}
				} else if (indexFormat == 5) {
					const u32 size = locations.U32(header + 8);
					const u32 count = locations.U32(header + 20);
					bigMetrics = header + 12;
					bool found = false;
					for (u32 j = 0; j < count && locations.ok && !found; ++j) {
						if (locations.U16(header + 24 + static_cast<u64>(j) * 2) == glyph) {
							start = imageData + static_cast<u64>(j) * size;
							end = start + size;
							found = true;
						}
					}
					if (!found) {
						return false;
					}
				} else {
					return false;
				}
				if (!locations.ok || end <= start) {
					return false;
				}
				Reader data{_cbdt};
				if (imageFormat == 17) {
					metrics.size = Vec2I(data.U8(start + 1), data.U8(start));
					metrics.bearingX = static_cast<i8>(data.U8(start + 2));
					metrics.bearingY = static_cast<i8>(data.U8(start + 3));
					png = data.Slice(start + 9, data.U32(start + 5));
				} else if (imageFormat == 18) {
					metrics.size = Vec2I(data.U8(start + 1), data.U8(start));
					metrics.bearingX = static_cast<i8>(data.U8(start + 2));
					metrics.bearingY = static_cast<i8>(data.U8(start + 3));
					png = data.Slice(start + 12, data.U32(start + 8));
				} else if (imageFormat == 19 && bigMetrics != 0) {
					metrics.size = Vec2I(locations.U8(bigMetrics + 1), locations.U8(bigMetrics));
					metrics.bearingX = static_cast<i8>(locations.U8(bigMetrics + 2));
					metrics.bearingY = static_cast<i8>(locations.U8(bigMetrics + 3));
					png = data.Slice(start + 4, data.U32(start));
				} else {
					return false;
				}
				metrics.ppem = strike.ppem;
				return data.ok && locations.ok && !png.empty() && end - start >= png.size();
			}
			return false;
		}

		Reader images{_sbix};
		u32 drawn = glyph;
		for (u32 dupes = 0; dupes <= MAX_DUPES; ++dupes) {
			if (drawn >= _glyphCount) {
				return false;
			}
			const u64 start = strike.offset + images.U32(strike.offset + 4 + static_cast<u64>(drawn) * 4);
			const u64 end = strike.offset + images.U32(strike.offset + 8 + static_cast<u64>(drawn) * 4);
			if (!images.ok || end < start + 8) {
				return false;
			}
			const u32 type = images.U32(start + 4);
			if (type == Tag('d', 'u', 'p', 'e')) {
				drawn = images.U16(start + 8);
				continue;
			}
			if (type != Tag('p', 'n', 'g', ' ')) {
				return false;
			}
			metrics.bearingX = images.I16(start);
			// bottom edge above baseline until image height is known
			metrics.bearingY = images.I16(start + 2);
			metrics.size = Vec2I(0, 0);
			metrics.ppem = strike.ppem;
			png = images.Slice(start + 8, end - start - 8);
			return images.ok && !png.empty();
		}
		return false;
	}

	bool ColorBitmapTables::Decode(u32 glyph, u16 ppem, ColorBitmap& out) const {
		const auto strike = std::find_if(_strikes.begin(), _strikes.end(), [ppem](const Strike& s) { return s.ppem == ppem; });
		std::span<const u8> png;
		if (strike == _strikes.end() || !FindImage(*strike, glyph, png, out)) {
			return false;
		}
		const bool bottomOrigin = _cbdt.empty();
		Vec2I size;
		if (!DecodeFontPNG(png, out.pixels, size) || size.x <= 0 || size.y <= 0) {
			out.pixels.clear();
			return false;
		}
		out.size = size;
		if (bottomOrigin) {
			out.bearingY += size.y;
		}
		for (size_t i = 0; i + 3 < out.pixels.size(); i += 4) {
			const u32 alpha = out.pixels[i + 3];
			if (alpha != 255) {
				for (size_t c = 0; c < 3; ++c) {
					out.pixels[i + c] = static_cast<u8>((out.pixels[i + c] * alpha + 127) / 255);
				}
			}
		}
		return true;
	}

	void ScaleColorBitmap(const ColorBitmap& source, f32 scale, ColorBitmap& out) {
		out.ppem = static_cast<u16>(std::lround(static_cast<f32>(source.ppem) * scale));
		out.bearingX = static_cast<i32>(std::lround(static_cast<f32>(source.bearingX) * scale));
		out.bearingY = static_cast<i32>(std::lround(static_cast<f32>(source.bearingY) * scale));
		const i32 width = std::max(1, static_cast<i32>(std::lround(static_cast<f32>(source.size.x) * scale)));
		const i32 height = std::max(1, static_cast<i32>(std::lround(static_cast<f32>(source.size.y) * scale)));
		out.size = Vec2I(width, height);
		if (width == source.size.x && height == source.size.y) {
			out.pixels.assign(source.pixels.begin(), source.pixels.end());
			return;
		}
		Vector<Tap> taps{GetMemoryResource(MemTag::UI)};
		Vector<Vec2I> spans{GetMemoryResource(MemTag::UI)};
		Vector<f32> rows{GetMemoryResource(MemTag::UI)};
		rows.assign(static_cast<size_t>(width) * static_cast<size_t>(source.size.y) * 4, 0.0f);
		AxisTaps(source.size.x, width, taps, spans);
		for (i32 y = 0; y < source.size.y; ++y) {
			for (i32 x = 0; x < width; ++x) {
				const Vec2I span = spans[static_cast<size_t>(x)];
				f32* to = &rows[(static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4];
				for (i32 t = span.x; t < span.x + span.y; ++t) {
					const Tap& tap = taps[static_cast<size_t>(t)];
					const u8* from = &source.pixels[(static_cast<size_t>(y) * static_cast<size_t>(source.size.x) + static_cast<size_t>(tap.index)) * 4];
					for (size_t c = 0; c < 4; ++c) {
						to[c] += static_cast<f32>(from[c]) * tap.weight;
					}
				}
			}
		}
		AxisTaps(source.size.y, height, taps, spans);
		out.pixels.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);
		for (i32 y = 0; y < height; ++y) {
			const Vec2I span = spans[static_cast<size_t>(y)];
			for (i32 x = 0; x < width; ++x) {
				f32 sum[4] = {};
				for (i32 t = span.x; t < span.x + span.y; ++t) {
					const Tap& tap = taps[static_cast<size_t>(t)];
					const f32* from = &rows[(static_cast<size_t>(tap.index) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4];
					for (size_t c = 0; c < 4; ++c) {
						sum[c] += from[c] * tap.weight;
					}
				}
				u8* to = &out.pixels[(static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4];
				for (size_t c = 0; c < 4; ++c) {
					to[c] = static_cast<u8>(std::clamp(std::lround(sum[c]), 0l, 255l));
				}
			}
		}
	}

} // namespace Shalltear::UI
