#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear::UI {

	struct LayoutGlyph {
		u32 glyph = 0;
		// unsubstituted default ignorable (skipped in matches unless listed, never drawn)
		bool ignorable = false;
	};

	// font units, y up
	struct GlyphPosition {
		i32 xAdvance = 0;
		i32 yAdvance = 0;
		i32 xOffset = 0;
		i32 yOffset = 0;
		i32 attachTo = -1;
	};

	// tables must outlive this object
	class LayoutLookups {
	public:
		virtual ~LayoutLookups() = default;
		bool HasLookups() const { return !_lookups.empty(); }
	protected:
		struct Lookup {
			u16 type = 0;
			u16 flag = 0;
			u16 markSet = 0;
			std::span<const u8> table;
			u16 subtables = 0;
		};

		void LoadLists(std::span<const u8> table, std::span<const u8> gdef, std::span<const u32> features);
		void RunLookups(Vector<LayoutGlyph>& glyphs) const;
		bool Skips(const Lookup& lookup, u32 glyph) const;
		bool IsMark(u32 glyph) const;
		size_t NextIndex(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t after) const;
		bool ApplyContext(u16 format, bool chained, std::span<const u8> subtable, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at,
						  size_t& next, u32 depth) const;

		template <typename Match>
		bool MatchForward(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t after, u32 count, Match&& match,
						  Vector<size_t>* positions) const;
		template <typename Match>
		bool MatchBackward(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t before, u32 count, Match&& match) const;

		virtual bool ApplySubtable(u16 type, std::span<const u8> subtable, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at,
								   size_t& next, u32 depth) const = 0;
	private:
		bool ReadLookup(u16 index, Lookup& out) const;
		bool ApplyAt(const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at, size_t& next, u32 depth) const;
		void ApplyRecords(std::span<const u8> records, u16 count, Vector<LayoutGlyph>& glyphs, Vector<size_t>& positions, u32 depth) const;

		std::span<const u8> _lookupList;
		std::span<const u8> _glyphClasses;
		std::span<const u8> _markAttachClasses;
		std::span<const u8> _markSets;
		Vector<u16> _lookups{GetMemoryResource(MemTag::UI)};
		// applications left in 1 run (fan-out within MAX_NESTING still exponential)
		mutable u32 _budget = 0;
	};

	// ccmp/locl/rlig/liga/clig/calt
	class GlyphSubstitution final : public LayoutLookups {
	public:
		void Load(std::span<const u8> gsub, std::span<const u8> gdef);
		void Apply(Vector<LayoutGlyph>& glyphs) const { RunLookups(glyphs); }
	protected:
		bool ApplySubtable(u16 type, std::span<const u8> subtable, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at, size_t& next,
						   u32 depth) const override;
	};

	// abvm/blwm/dist/kern/mark/mkmk, no cursive attachment
	class GlyphPositioning final : public LayoutLookups {
	public:
		void Load(std::span<const u8> gpos, std::span<const u8> gdef);
		// positions[i].xAdvance = glyph's advance on entry, offsets relative to pen on return
		void Apply(Vector<LayoutGlyph>& glyphs, Vector<GlyphPosition>& positions) const;
	protected:
		bool ApplySubtable(u16 type, std::span<const u8> subtable, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at, size_t& next,
						   u32 depth) const override;
	private:
		bool AttachMark(std::span<const u8> subtable, const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t at, u16 type) const;

		mutable Vector<GlyphPosition>* _positions = nullptr;
	};

} // namespace Shalltear::UI
