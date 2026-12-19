#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::UI {

	// RGBA8 premultiplied, top row 1st, strike px
	struct ColorBitmap {
		Vector<u8> pixels{GetMemoryResource(MemTag::UI)};
		Vec2I size{};
		i32 bearingX = 0;
		// top edge above baseline
		i32 bearingY = 0;
		u16 ppem = 0;
	};

	// tables must outlive this object
	class ColorBitmapTables {
	public:
		void Load(std::span<const u8> cblc, std::span<const u8> cbdt, std::span<const u8> sbix, u32 glyphCount);
		bool HasStrikes() const { return !_strikes.empty(); }
		bool HasGlyph(u32 glyph) const;
		u16 PickPpem(u16 sizePx) const;
		bool Decode(u32 glyph, u16 ppem, ColorBitmap& out) const;
	private:
		struct Strike {
			u16 ppem = 0;
			// CBLC BitmapSize record, or sbix strike start
			u64 offset = 0;
		};
		bool FindImage(const Strike& strike, u32 glyph, std::span<const u8>& png, ColorBitmap& metrics) const;

		std::span<const u8> _cblc;
		std::span<const u8> _cbdt;
		std::span<const u8> _sbix;
		u32 _glyphCount = 0;
		Vector<Strike> _strikes{GetMemoryResource(MemTag::UI)};
	};

	// premultiplied in + out
	void ScaleColorBitmap(const ColorBitmap& source, f32 scale, ColorBitmap& out);

} // namespace Shalltear::UI
