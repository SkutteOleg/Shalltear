#include "UI/GlyphLayout.h"

#include "UI/OpenTypeTables.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <iterator>

namespace Shalltear::UI {

	namespace {

		using OpenType::ClassOf;
		using OpenType::CoverageIndex;
		using OpenType::Reader;
		using OpenType::Tag;

		constexpr u32 SUBSTITUTION_FEATURES[] = {Tag('c', 'c', 'm', 'p'), Tag('l', 'o', 'c', 'l'), Tag('r', 'l', 'i', 'g'),
												 Tag('l', 'i', 'g', 'a'), Tag('c', 'l', 'i', 'g'), Tag('c', 'a', 'l', 't')};
		constexpr u32 POSITIONING_FEATURES[] = {Tag('a', 'b', 'v', 'm'), Tag('b', 'l', 'w', 'm'), Tag('d', 'i', 's', 't'),
												Tag('k', 'e', 'r', 'n'), Tag('m', 'a', 'r', 'k'), Tag('m', 'k', 'm', 'k')};
		constexpr u32 MAX_NESTING = 8;
		constexpr u32 MAX_APPLICATIONS = 4096;
		constexpr size_t MAX_GLYPHS = 64;
		constexpr u16 IGNORE_BASE = 0x0002;
		constexpr u16 IGNORE_LIGATURES = 0x0004;
		constexpr u16 IGNORE_MARKS = 0x0008;
		constexpr u16 USE_MARK_FILTERING_SET = 0x0010;
		constexpr u16 MARK_ATTACHMENT_TYPE = 0xFF00;
		constexpr u16 GLYPH_FILTERS = IGNORE_BASE | IGNORE_LIGATURES | IGNORE_MARKS | USE_MARK_FILTERING_SET | MARK_ATTACHMENT_TYPE;

		enum class GlyphClass : u16 {
			None = 0,
			Base = 1,
			Ligature = 2,
			Mark = 3,
		};

		enum class MarkAttach : u16 {
			Base = 4,
			Ligature = 5,
			Mark = 6,
		};

		u64 At(u32 index, u32 stride, u64 offset = 0) {
			return offset + static_cast<u64>(index) * stride;
		}

		void ShiftPositions(Vector<size_t>& positions, size_t from, std::ptrdiff_t delta) {
			for (size_t k = from; k < positions.size(); ++k) {
				const std::ptrdiff_t moved = static_cast<std::ptrdiff_t>(positions[k]) + delta;
				positions[k] = moved > 0 ? static_cast<size_t>(moved) : 0;
			}
		}

		u32 ValueSize(u16 format) {
			return static_cast<u32>(std::popcount(static_cast<u32>(format & 0xFFu))) * 2u;
		}

		void AddValue(Reader& table, u64 offset, u16 format, GlyphPosition& position) {
			u64 field = offset;
			auto next = [&](u16 bit) -> i32 {
				if ((format & bit) == 0) {
					return 0;
				}
				const i32 value = table.I16(field);
				field += 2;
				return value;
			};
			position.xOffset += next(0x1);
			position.yOffset += next(0x2);
			position.xAdvance += next(0x4);
			position.yAdvance += next(0x8);
		}

		bool ReadAnchor(std::span<const u8> anchor, i32& x, i32& y) {
			Reader table{anchor};
			const u16 format = table.U16(0);
			x = table.I16(2);
			y = table.I16(4);
			return table.ok && format >= 1 && format <= 3;
		}

	} // anonymous namespace

	void LayoutLookups::LoadLists(std::span<const u8> source, std::span<const u8> gdef, std::span<const u32> wanted) {
		_lookups.clear();
		_lookupList = {};
		_glyphClasses = {};
		_markAttachClasses = {};
		_markSets = {};
		Reader table{source};
		if (table.U16(0) != 1) {
			return;
		}
		Reader scripts{table.From(table.U16(4))};
		Reader features{table.From(table.U16(6))};
		const std::span<const u8> lookupList = table.From(table.U16(8));
		const u16 scriptCount = scripts.U16(0);
		u16 scriptOffset = 0;
		for (const u32 tag : {Tag('D', 'F', 'L', 'T'), Tag('d', 'f', 'l', 't'), Tag('l', 'a', 't', 'n')}) {
			for (u32 i = 0; i < scriptCount && scripts.ok && scriptOffset == 0; ++i) {
				if (scripts.U32(At(i, 6, 2)) == tag) {
					scriptOffset = scripts.U16(At(i, 6, 6));
				}
			}
		}
		if (scriptOffset == 0 || !table.ok || !scripts.ok) {
			return;
		}
		Reader script{scripts.From(scriptOffset)};
		const u16 langSysOffset = script.U16(0);
		if (langSysOffset == 0 || !script.ok) {
			return;
		}
		Reader langSys{script.From(langSysOffset)};
		const u16 featureTotal = features.U16(0);
		auto take = [&](u16 featureIndex, bool required) {
			if (featureIndex >= featureTotal) {
				return;
			}
			const u32 tag = features.U32(At(featureIndex, 6, 2));
			if (!required && std::find(wanted.begin(), wanted.end(), tag) == wanted.end()) {
				return;
			}
			Reader feature{features.From(features.U16(At(featureIndex, 6, 6)))};
			const u16 count = feature.U16(2);
			for (u32 i = 0; i < count && feature.ok; ++i) {
				const u16 lookup = feature.U16(At(i, 2, 4));
				if (feature.ok) {
					_lookups.push_back(lookup);
				}
			}
		};
		const u16 required = langSys.U16(2);
		if (required != 0xFFFF) {
			take(required, true);
		}
		const u16 featureCount = langSys.U16(4);
		for (u32 i = 0; i < featureCount && langSys.ok; ++i) {
			take(langSys.U16(At(i, 2, 6)), false);
		}
		std::sort(_lookups.begin(), _lookups.end());
		_lookups.erase(std::unique(_lookups.begin(), _lookups.end()), _lookups.end());
		_lookupList = lookupList;

		Reader definitions{gdef};
		if (definitions.U16(0) == 1) {
			const u16 minor = definitions.U16(2);
			if (const u16 offset = definitions.U16(4)) {
				_glyphClasses = definitions.From(offset);
			}
			if (const u16 offset = definitions.U16(10)) {
				_markAttachClasses = definitions.From(offset);
			}
			if (minor >= 2) {
				if (const u16 offset = definitions.U16(12)) {
					_markSets = definitions.From(offset);
				}
			}
			if (!definitions.ok) {
				_glyphClasses = {};
				_markAttachClasses = {};
				_markSets = {};
			}
		}
	}

	bool LayoutLookups::ReadLookup(u16 index, Lookup& out) const {
		Reader list{_lookupList};
		if (index >= list.U16(0)) {
			return false;
		}
		Reader lookup{list.From(list.U16(At(index, 2, 2)))};
		out.type = lookup.U16(0);
		out.flag = lookup.U16(2);
		out.subtables = lookup.U16(4);
		out.table = lookup.bytes;
		out.markSet = (out.flag & USE_MARK_FILTERING_SET) != 0 ? lookup.U16(At(out.subtables, 2, 6)) : u16{0};
		return list.ok && lookup.ok;
	}

	bool LayoutLookups::IsMark(u32 glyph) const {
		return !_glyphClasses.empty() && static_cast<GlyphClass>(ClassOf(_glyphClasses, glyph)) == GlyphClass::Mark;
	}

	bool LayoutLookups::Skips(const Lookup& lookup, u32 glyph) const {
		if ((lookup.flag & GLYPH_FILTERS) == 0 || _glyphClasses.empty()) {
			return false;
		}
		const GlyphClass glyphClass = static_cast<GlyphClass>(ClassOf(_glyphClasses, glyph));
		if (glyphClass == GlyphClass::Base) {
			return (lookup.flag & IGNORE_BASE) != 0;
		}
		if (glyphClass == GlyphClass::Ligature) {
			return (lookup.flag & IGNORE_LIGATURES) != 0;
		}
		if (glyphClass != GlyphClass::Mark) {
			return false;
		}
		if ((lookup.flag & IGNORE_MARKS) != 0) {
			return true;
		}
		if ((lookup.flag & USE_MARK_FILTERING_SET) != 0) {
			Reader sets{_markSets};
			if (sets.U16(0) != 1 || lookup.markSet >= sets.U16(2)) {
				return true;
			}
			return CoverageIndex(sets.From(sets.U32(At(lookup.markSet, 4, 4))), glyph) < 0;
		}
		const u16 attachment = static_cast<u16>(lookup.flag >> 8);
		return attachment != 0 && ClassOf(_markAttachClasses, glyph) != attachment;
	}

	size_t LayoutLookups::NextIndex(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t after) const {
		for (size_t at = after + 1; at < glyphs.size(); ++at) {
			if (!glyphs[at].ignorable && !Skips(lookup, glyphs[at].glyph)) {
				return at;
			}
		}
		return glyphs.size();
	}

	template <typename Match>
	bool LayoutLookups::MatchForward(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t after, u32 count, Match&& match,
									 Vector<size_t>* positions) const {
		size_t at = after + 1;
		for (u32 k = 0; k < count; ++k) {
			for (;; ++at) {
				if (at >= glyphs.size()) {
					return false;
				}
				if (Skips(lookup, glyphs[at].glyph)) {
					continue;
				}
				if (match(k, glyphs[at].glyph)) {
					break;
				}
				if (!glyphs[at].ignorable) {
					return false;
				}
			}
			if (positions) {
				positions->push_back(at);
			}
			++at;
		}
		return true;
	}

	template <typename Match>
	bool LayoutLookups::MatchBackward(const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t before, u32 count, Match&& match) const {
		size_t at = before;
		for (u32 k = 0; k < count; ++k) {
			for (;;) {
				if (at == 0) {
					return false;
				}
				--at;
				if (Skips(lookup, glyphs[at].glyph)) {
					continue;
				}
				if (match(k, glyphs[at].glyph)) {
					break;
				}
				if (!glyphs[at].ignorable) {
					return false;
				}
			}
		}
		return true;
	}

	void LayoutLookups::ApplyRecords(std::span<const u8> bytes, u16 count, Vector<LayoutGlyph>& glyphs, Vector<size_t>& positions, u32 depth) const {
		Reader records{bytes};
		if (depth >= MAX_NESTING) {
			return;
		}
		for (u32 r = 0; r < count && records.ok; ++r) {
			const u16 sequenceIndex = records.U16(At(r, 4));
			const u16 lookupIndex = records.U16(At(r, 4, 2));
			Lookup nested;
			if (!records.ok || sequenceIndex >= positions.size() || !ReadLookup(lookupIndex, nested)) {
				continue;
			}
			const size_t at = positions[sequenceIndex];
			if (at >= glyphs.size() || Skips(nested, glyphs[at].glyph)) {
				continue;
			}
			const size_t before = glyphs.size();
			size_t ignored = 0;
			if (!ApplyAt(nested, glyphs, at, ignored, depth + 1)) {
				continue;
			}
			const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(glyphs.size()) - static_cast<std::ptrdiff_t>(before);
			if (delta > 0) {
				positions.insert(positions.begin() + sequenceIndex + 1, static_cast<size_t>(delta), at);
				for (std::ptrdiff_t k = 1; k <= delta; ++k) {
					positions[sequenceIndex + static_cast<size_t>(k)] = at + static_cast<size_t>(k);
				}
				ShiftPositions(positions, sequenceIndex + static_cast<size_t>(delta) + 1, delta);
			} else if (delta < 0) {
				const size_t removed = std::min<size_t>(static_cast<size_t>(-delta), positions.size() - sequenceIndex - 1);
				positions.erase(positions.begin() + sequenceIndex + 1, positions.begin() + sequenceIndex + 1 + removed);
				ShiftPositions(positions, sequenceIndex + 1, delta);
			}
		}
	}

	bool LayoutLookups::ApplyAt(const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at, size_t& next, u32 depth) const {
		if (_budget == 0) {
			return false;
		}
		--_budget;
		Reader table{lookup.table};
		for (u32 s = 0; s < lookup.subtables && table.ok; ++s) {
			const std::span<const u8> subtable = table.From(table.U16(At(s, 2, 6)));
			if (table.ok && ApplySubtable(lookup.type, subtable, lookup, glyphs, at, next, depth)) {
				return true;
			}
		}
		return false;
	}

	bool LayoutLookups::ApplyContext(u16 format, bool chained, std::span<const u8> bytes, const Lookup& lookup, Vector<LayoutGlyph>& glyphs,
									 size_t at, size_t& next, u32 depth) const {
		Reader sub{bytes};
		const u32 glyph = glyphs[at].glyph;
		Vector<size_t> positions{GetMemoryResource(MemTag::UI)};
		auto finish = [&] {
			next = std::min(positions.empty() ? at + 1 : positions.back() + 1, glyphs.size());
			return true;
		};

		if (!chained) {
			if (format == 1 || format == 2) {
				if (CoverageIndex(sub.From(sub.U16(2)), glyph) < 0) {
					return false;
				}
				const std::span<const u8> classes = format == 2 ? sub.From(sub.U16(4)) : std::span<const u8>{};
				const u32 key = format == 2 ? ClassOf(classes, glyph) : static_cast<u32>(CoverageIndex(sub.From(sub.U16(2)), glyph));
				const u64 setCount = format == 2 ? 6 : 4;
				if (key >= sub.U16(setCount)) {
					return false;
				}
				const u16 setOffset = sub.U16(At(key, 2, setCount + 2));
				if (setOffset == 0 || !sub.ok) {
					return false;
				}
				Reader set{sub.From(setOffset)};
				const u16 rules = set.U16(0);
				for (u32 r = 0; r < rules && set.ok; ++r) {
					Reader rule{set.From(set.U16(At(r, 2, 2)))};
					const u16 glyphCount = rule.U16(0);
					const u16 records = rule.U16(2);
					if (!rule.ok || glyphCount == 0 || !rule.Fits(4, At(glyphCount - 1u, 2) + At(records, 4))) {
						continue;
					}
					positions.assign(1, at);
					const bool matched = MatchForward(
						lookup, glyphs, at, glyphCount - 1u,
						[&](u32 k, u32 candidate) {
							const u16 wanted = rule.U16(At(k, 2, 4));
							return format == 2 ? ClassOf(classes, candidate) == wanted : candidate == wanted;
						},
						&positions);
					if (!matched) {
						continue;
					}
					ApplyRecords(rule.From(At(glyphCount - 1u, 2, 4)), records, glyphs, positions, depth);
					return finish();
				}
				return false;
			}
			if (format == 3) {
				const u16 glyphCount = sub.U16(2);
				const u16 records = sub.U16(4);
				if (glyphCount == 0 || CoverageIndex(sub.From(sub.U16(6)), glyph) < 0) {
					return false;
				}
				positions.assign(1, at);
				const bool matched = MatchForward(
					lookup, glyphs, at, glyphCount - 1u,
					[&](u32 k, u32 candidate) { return CoverageIndex(sub.From(sub.U16(At(k + 1, 2, 6))), candidate) >= 0; }, &positions);
				if (!matched || !sub.ok) {
					return false;
				}
				ApplyRecords(sub.From(At(glyphCount, 2, 6)), records, glyphs, positions, depth);
				return finish();
			}
			return false;
		}

		if (format == 1 || format == 2) {
			if (CoverageIndex(sub.From(sub.U16(2)), glyph) < 0) {
				return false;
			}
			const std::span<const u8> backtrackClasses = format == 2 ? sub.From(sub.U16(4)) : std::span<const u8>{};
			const std::span<const u8> inputClasses = format == 2 ? sub.From(sub.U16(6)) : std::span<const u8>{};
			const std::span<const u8> lookaheadClasses = format == 2 ? sub.From(sub.U16(8)) : std::span<const u8>{};
			const u32 key = format == 2 ? ClassOf(inputClasses, glyph) : static_cast<u32>(CoverageIndex(sub.From(sub.U16(2)), glyph));
			const u64 setCount = format == 2 ? 10 : 4;
			if (key >= sub.U16(setCount)) {
				return false;
			}
			const u16 setOffset = sub.U16(At(key, 2, setCount + 2));
			if (setOffset == 0 || !sub.ok) {
				return false;
			}
			Reader set{sub.From(setOffset)};
			const u16 rules = set.U16(0);
			for (u32 r = 0; r < rules && set.ok; ++r) {
				Reader rule{set.From(set.U16(At(r, 2, 2)))};
				const u16 backtrackCount = rule.U16(0);
				const u64 backtrack = 2;
				const u64 inputAt = backtrack + At(backtrackCount, 2);
				const u16 inputCount = rule.U16(inputAt);
				if (inputCount == 0) {
					continue;
				}
				const u64 input = inputAt + 2;
				const u64 lookaheadAt = input + At(inputCount - 1u, 2);
				const u16 lookaheadCount = rule.U16(lookaheadAt);
				const u64 lookahead = lookaheadAt + 2;
				const u64 recordsAt = lookahead + At(lookaheadCount, 2);
				const u16 records = rule.U16(recordsAt);
				if (!rule.ok || !rule.Fits(recordsAt + 2, At(records, 4))) {
					continue;
				}
				auto matches = [&](std::span<const u8> classes, u64 sequence) {
					return [&rule, classes, sequence, format](u32 k, u32 candidate) {
						const u16 wanted = rule.U16(At(k, 2, sequence));
						return format == 2 ? ClassOf(classes, candidate) == wanted : candidate == wanted;
					};
				};
				positions.assign(1, at);
				if (!MatchBackward(lookup, glyphs, at, backtrackCount, matches(backtrackClasses, backtrack)) ||
					!MatchForward(lookup, glyphs, at, inputCount - 1u, matches(inputClasses, input), &positions) ||
					!MatchForward(lookup, glyphs, positions.back(), lookaheadCount, matches(lookaheadClasses, lookahead), nullptr)) {
					continue;
				}
				ApplyRecords(rule.From(recordsAt + 2), records, glyphs, positions, depth);
				return finish();
			}
			return false;
		}
		if (format == 3) {
			const u16 backtrackCount = sub.U16(2);
			const u64 backtrack = 4;
			const u64 inputAt = backtrack + At(backtrackCount, 2);
			const u16 inputCount = sub.U16(inputAt);
			const u64 input = inputAt + 2;
			const u64 lookaheadAt = input + At(inputCount, 2);
			const u16 lookaheadCount = sub.U16(lookaheadAt);
			const u64 lookahead = lookaheadAt + 2;
			const u64 recordsAt = lookahead + At(lookaheadCount, 2);
			const u16 records = sub.U16(recordsAt);
			if (!sub.ok || inputCount == 0 || CoverageIndex(sub.From(sub.U16(input)), glyph) < 0) {
				return false;
			}
			auto covered = [&](u64 sequence, u32 skip) {
				return [&sub, sequence, skip](u32 k, u32 candidate) {
					return CoverageIndex(sub.From(sub.U16(At(k + skip, 2, sequence))), candidate) >= 0;
				};
			};
			positions.assign(1, at);
			if (!MatchBackward(lookup, glyphs, at, backtrackCount, covered(backtrack, 0)) ||
				!MatchForward(lookup, glyphs, at, inputCount - 1u, covered(input, 1), &positions) ||
				!MatchForward(lookup, glyphs, positions.back(), lookaheadCount, covered(lookahead, 0), nullptr) || !sub.ok) {
				return false;
			}
			ApplyRecords(sub.From(recordsAt + 2), records, glyphs, positions, depth);
			return finish();
		}
		return false;
	}

	void LayoutLookups::RunLookups(Vector<LayoutGlyph>& glyphs) const {
		_budget = MAX_APPLICATIONS;
		for (const u16 index : _lookups) {
			Lookup lookup;
			if (!ReadLookup(index, lookup)) {
				continue;
			}
			for (size_t at = 0; at < glyphs.size();) {
				const size_t before = glyphs.size();
				size_t next = at + 1;
				if (!Skips(lookup, glyphs[at].glyph) && ApplyAt(lookup, glyphs, at, next, 0)) {
					next = std::max(next, glyphs.size() < before ? at : at + 1);
				} else {
					next = at + 1;
				}
				at = next;
			}
		}
	}

	void GlyphSubstitution::Load(std::span<const u8> gsub, std::span<const u8> gdef) {
		LoadLists(gsub, gdef, SUBSTITUTION_FEATURES);
	}

	bool GlyphSubstitution::ApplySubtable(u16 type, std::span<const u8> bytes, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at,
										  size_t& next, u32 depth) const {
		Reader sub{bytes};
		const u16 format = sub.U16(0);
		const u32 glyph = glyphs[at].glyph;
		switch (type) {
		case 1: {
			const i32 index = CoverageIndex(sub.From(sub.U16(2)), glyph);
			if (index < 0) {
				return false;
			}
			u32 replaced = 0;
			if (format == 1) {
				replaced = static_cast<u32>(static_cast<i32>(glyph) + sub.I16(4)) & 0xFFFFu;
			} else if (format == 2 && index < sub.U16(4)) {
				replaced = sub.U16(At(static_cast<u32>(index), 2, 6));
			} else {
				return false;
			}
			if (!sub.ok) {
				return false;
			}
			glyphs[at] = LayoutGlyph{replaced, false};
			next = at + 1;
			return true;
		}
		case 2: {
			const i32 index = CoverageIndex(sub.From(sub.U16(2)), glyph);
			if (format != 1 || index < 0 || index >= sub.U16(4)) {
				return false;
			}
			Reader sequence{sub.From(sub.U16(At(static_cast<u32>(index), 2, 6)))};
			const u16 count = sequence.U16(0);
			if (!sub.ok || !sequence.ok || !sequence.Fits(2, At(count, 2)) || glyphs.size() - 1 + count > MAX_GLYPHS) {
				return false;
			}
			glyphs.erase(glyphs.begin() + static_cast<std::ptrdiff_t>(at));
			for (u32 k = 0; k < count; ++k) {
				glyphs.insert(glyphs.begin() + static_cast<std::ptrdiff_t>(at + k), LayoutGlyph{sequence.U16(At(k, 2, 2)), false});
			}
			next = at + count;
			return true;
		}
		case 4: {
			const i32 index = CoverageIndex(sub.From(sub.U16(2)), glyph);
			if (format != 1 || index < 0 || index >= sub.U16(4)) {
				return false;
			}
			Reader set{sub.From(sub.U16(At(static_cast<u32>(index), 2, 6)))};
			const u16 count = set.U16(0);
			Vector<size_t> positions{GetMemoryResource(MemTag::UI)};
			for (u32 l = 0; l < count && set.ok; ++l) {
				Reader ligature{set.From(set.U16(At(l, 2, 2)))};
				const u16 replaced = ligature.U16(0);
				const u16 components = ligature.U16(2);
				if (!ligature.ok || components == 0 || !ligature.Fits(4, At(components - 1u, 2))) {
					continue;
				}
				positions.clear();
				if (!MatchForward(lookup, glyphs, at, components - 1u, [&](u32 k, u32 candidate) { return candidate == ligature.U16(At(k, 2, 4)); }, &positions)) {
					continue;
				}
				for (auto it = positions.rbegin(); it != positions.rend(); ++it) {
					glyphs.erase(glyphs.begin() + static_cast<std::ptrdiff_t>(*it));
				}
				glyphs[at] = LayoutGlyph{replaced, false};
				next = at + 1;
				return true;
			}
			return false;
		}
		case 5:
		case 6:
			return ApplyContext(format, type == 6, bytes, lookup, glyphs, at, next, depth);
		case 7: {
			const u16 extensionType = sub.U16(2);
			const std::span<const u8> extension = sub.From(sub.U32(4));
			if (format != 1 || !sub.ok || extensionType == 7) {
				return false;
			}
			return ApplySubtable(extensionType, extension, lookup, glyphs, at, next, depth);
		}
		default:
			return false;
		}
	}

	void GlyphPositioning::Load(std::span<const u8> gpos, std::span<const u8> gdef) {
		LoadLists(gpos, gdef, POSITIONING_FEATURES);
	}

	void GlyphPositioning::Apply(Vector<LayoutGlyph>& glyphs, Vector<GlyphPosition>& positions) const {
		positions.resize(glyphs.size());
		_positions = &positions;
		RunLookups(glyphs);
		_positions = nullptr;
		for (size_t i = 0; i < glyphs.size(); ++i) {
			if (IsMark(glyphs[i].glyph)) {
				positions[i].xAdvance = 0;
				positions[i].yAdvance = 0;
			}
		}
		for (size_t i = 0; i < positions.size(); ++i) {
			const i32 base = positions[i].attachTo;
			if (base < 0 || static_cast<size_t>(base) >= i) {
				continue;
			}
			positions[i].xOffset += positions[static_cast<size_t>(base)].xOffset;
			positions[i].yOffset += positions[static_cast<size_t>(base)].yOffset;
			for (size_t k = static_cast<size_t>(base); k < i; ++k) {
				positions[i].xOffset -= positions[k].xAdvance;
				positions[i].yOffset -= positions[k].yAdvance;
			}
		}
	}

	bool GlyphPositioning::AttachMark(std::span<const u8> bytes, const Lookup& lookup, const Vector<LayoutGlyph>& glyphs, size_t at, u16 type) const {
		Reader sub{bytes};
		const i32 markIndex = CoverageIndex(sub.From(sub.U16(2)), glyphs[at].glyph);
		if (sub.U16(0) != 1 || markIndex < 0) {
			return false;
		}
		size_t base = at;
		bool found = false;
		while (base > 0 && !found) {
			--base;
			if (glyphs[base].ignorable || (type != static_cast<u16>(MarkAttach::Mark) && Skips(lookup, glyphs[base].glyph))) {
				continue;
			}
			const bool mark = IsMark(glyphs[base].glyph);
			if (type == static_cast<u16>(MarkAttach::Mark)) {
				if (!mark) {
					return false;
				}
				found = true;
			} else if (!mark) {
				found = true;
			}
		}
		const i32 baseIndex = found ? CoverageIndex(sub.From(sub.U16(4)), glyphs[base].glyph) : -1;
		const u16 classCount = sub.U16(6);
		Reader marks{sub.From(sub.U16(8))};
		Reader bases{sub.From(sub.U16(10))};
		if (baseIndex < 0 || static_cast<u32>(markIndex) >= marks.U16(0) || static_cast<u32>(baseIndex) >= bases.U16(0)) {
			return false;
		}
		const u16 markClass = marks.U16(At(static_cast<u32>(markIndex), 4, 2));
		const u16 markAnchor = marks.U16(At(static_cast<u32>(markIndex), 4, 4));
		if (markClass >= classCount || markAnchor == 0) {
			return false;
		}
		Reader anchors = bases;
		u64 baseAnchorAt = 0;
		if (type == static_cast<u16>(MarkAttach::Ligature)) {
			anchors = Reader{bases.From(bases.U16(At(static_cast<u32>(baseIndex), 2, 2)))};
			const u16 components = anchors.U16(0);
			if (components == 0) {
				return false;
			}
			baseAnchorAt = At((components - 1u) * classCount + markClass, 2, 2);
		} else {
			baseAnchorAt = At(static_cast<u32>(baseIndex) * classCount + markClass, 2, 2);
		}
		const u16 baseAnchor = anchors.U16(baseAnchorAt);
		i32 markX = 0;
		i32 markY = 0;
		i32 baseX = 0;
		i32 baseY = 0;
		if (!sub.ok || !marks.ok || !anchors.ok || baseAnchor == 0 || !ReadAnchor(marks.From(markAnchor), markX, markY) ||
			!ReadAnchor(anchors.From(baseAnchor), baseX, baseY)) {
			return false;
		}
		GlyphPosition& position = (*_positions)[at];
		position.xOffset = baseX - markX;
		position.yOffset = baseY - markY;
		position.attachTo = static_cast<i32>(base);
		return true;
	}

	bool GlyphPositioning::ApplySubtable(u16 type, std::span<const u8> bytes, const Lookup& lookup, Vector<LayoutGlyph>& glyphs, size_t at,
										 size_t& next, u32 depth) const {
		Reader sub{bytes};
		const u16 format = sub.U16(0);
		const u32 glyph = glyphs[at].glyph;
		Vector<GlyphPosition>& positions = *_positions;
		switch (type) {
		case 1: {
			const i32 index = CoverageIndex(sub.From(sub.U16(2)), glyph);
			const u16 valueFormat = sub.U16(4);
			if (index < 0) {
				return false;
			}
			if (format == 1) {
				AddValue(sub, 6, valueFormat, positions[at]);
			} else if (format == 2 && index < sub.U16(6)) {
				AddValue(sub, At(static_cast<u32>(index), ValueSize(valueFormat), 8), valueFormat, positions[at]);
			} else {
				return false;
			}
			next = at + 1;
			return sub.ok;
		}
		case 2: {
			const i32 index = CoverageIndex(sub.From(sub.U16(2)), glyph);
			const u16 firstFormat = sub.U16(4);
			const u16 secondFormat = sub.U16(6);
			const size_t second = NextIndex(lookup, glyphs, at);
			if (index < 0 || second >= glyphs.size()) {
				return false;
			}
			const u32 firstSize = ValueSize(firstFormat);
			const u32 recordSize = firstSize + ValueSize(secondFormat);
			if (format == 1) {
				if (static_cast<u32>(index) >= sub.U16(8)) {
					return false;
				}
				Reader set{sub.From(sub.U16(At(static_cast<u32>(index), 2, 10)))};
				const u16 count = set.U16(0);
				u32 low = 0;
				u32 high = count;
				while (low < high && set.ok) {
					const u32 middle = (low + high) / 2;
					const u64 record = At(middle, 2 + recordSize, 2);
					const u16 candidate = set.U16(record);
					if (candidate == glyphs[second].glyph) {
						AddValue(set, record + 2, firstFormat, positions[at]);
						AddValue(set, record + 2 + firstSize, secondFormat, positions[second]);
						next = secondFormat != 0 ? second + 1 : second;
						return set.ok;
					}
					if (candidate < glyphs[second].glyph) {
						low = middle + 1;
					} else {
						high = middle;
					}
				}
				return false;
			}
			if (format == 2) {
				const u16 firstClass = ClassOf(sub.From(sub.U16(8)), glyph);
				const u16 secondClass = ClassOf(sub.From(sub.U16(10)), glyphs[second].glyph);
				const u16 firstCount = sub.U16(12);
				const u16 secondCount = sub.U16(14);
				if (firstClass >= firstCount || secondClass >= secondCount) {
					return false;
				}
				const u64 record = At(static_cast<u32>(firstClass) * secondCount + secondClass, recordSize, 16);
				AddValue(sub, record, firstFormat, positions[at]);
				AddValue(sub, record + firstSize, secondFormat, positions[second]);
				next = secondFormat != 0 ? second + 1 : second;
				return sub.ok;
			}
			return false;
		}
		case 4:
		case 5:
		case 6:
			if (!AttachMark(bytes, lookup, glyphs, at, type)) {
				return false;
			}
			next = at + 1;
			return true;
		case 7:
		case 8:
			return ApplyContext(format, type == 8, bytes, lookup, glyphs, at, next, depth);
		case 9: {
			const u16 extensionType = sub.U16(2);
			const std::span<const u8> extension = sub.From(sub.U32(4));
			if (format != 1 || !sub.ok || extensionType == 9) {
				return false;
			}
			return ApplySubtable(extensionType, extension, lookup, glyphs, at, next, depth);
		}
		default:
			return false;
		}
	}

} // namespace Shalltear::UI
