#include "UI/RichText.h"

#include "UI/UIInternal.h"

#include "Shalltear/Core/ParseFloat.h"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace Shalltear::UI {

	namespace {

		constexpr size_t MAX_TAG = 256;

		enum class TagKind : u8 {
			Bold,
			Italic,
			Underline,
			Strike,
			Mark,
			Color,
			Alpha,
			Size,
			Font,
			Weight,
			Spacing,
			LineHeight,
			Offset,
			Sub,
			Super,
			Lower,
			Upper,
			SmallCaps,
			NoBreak,
			Monospace,
			Space,
			Sprite,
		};

		struct NamedTag {
			std::string_view name;
			TagKind kind;
			bool takesValue;
		};

		constexpr NamedTag Tags[] = {
			{"b", TagKind::Bold, false},
			{"i", TagKind::Italic, false},
			{"u", TagKind::Underline, false},
			{"s", TagKind::Strike, false},
			{"mark", TagKind::Mark, true},
			{"color", TagKind::Color, true},
			{"alpha", TagKind::Alpha, true},
			{"size", TagKind::Size, true},
			{"font", TagKind::Font, true},
			{"font-weight", TagKind::Weight, true},
			{"cspace", TagKind::Spacing, true},
			{"line-height", TagKind::LineHeight, true},
			{"voffset", TagKind::Offset, true},
			{"sub", TagKind::Sub, false},
			{"sup", TagKind::Super, false},
			{"lowercase", TagKind::Lower, false},
			{"uppercase", TagKind::Upper, false},
			{"allcaps", TagKind::Upper, false},
			{"smallcaps", TagKind::SmallCaps, false},
			{"nobr", TagKind::NoBreak, false},
			{"mspace", TagKind::Monospace, true},
		};

		constexpr std::string_view Ignored[] = {"a", "align", "gradient", "indent", "line-indent", "link", "margin", "margin-left",
												"margin-right", "pos", "style", "width"};

		struct TagEntry {
			TagKind kind = TagKind::Bold;
			Color color{};
			RichAmount amount{};
			Handle<FontAsset> font;
			bool fontKnown = false;
			u16 weight = 0;
			u16 image = NO_RICH_IMAGE;
			f32 alpha = 1.0f;
		};

		struct TagParts {
			std::string_view name;
			std::string_view value;
			std::string_view body;
			bool closing = false;
		};

		struct SpriteTag {
			std::string_view sheet;
			std::string_view name;
			u32 index = 0;
			bool byName = false;
			bool byIndex = false;
			bool tint = false;
			Color color{};
			bool hasColor = false;
		};

		constexpr u32 NO_SPRITE = ~u32{0};

		std::string_view Trim(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			if (begin == std::string_view::npos) {
				return {};
			}
			const size_t end = text.find_last_not_of(" \t\r\n");
			return text.substr(begin, end - begin + 1);
		}

		bool SameName(std::string_view text, std::string_view lower) {
			if (text.size() != lower.size()) {
				return false;
			}
			for (size_t i = 0; i < text.size(); ++i) {
				if (std::tolower(static_cast<unsigned char>(text[i])) != lower[i]) {
					return false;
				}
			}
			return true;
		}

		std::string_view Unquote(std::string_view value) {
			if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front()) {
				return value.substr(1, value.size() - 2);
			}
			return value;
		}

		bool SplitTag(std::string_view body, TagParts& out) {
			if (body.empty() || std::isspace(static_cast<unsigned char>(body.front()))) {
				return false;
			}
			body = Trim(body);
			out.body = body;
			if (body.front() == '/') {
				out.closing = true;
				out.name = body.substr(1);
				return !out.name.empty() && out.name.find_first_of(" \t=") == std::string_view::npos;
			}
			if (body.front() == '#') {
				out.name = "color";
				out.value = body;
				return true;
			}
			const size_t split = body.find_first_of("= \t");
			out.name = body.substr(0, split);
			if (split == std::string_view::npos) {
				return true;
			}
			std::string_view rest = Trim(body.substr(split));
			if (!rest.empty() && rest.front() == '=') {
				rest = Trim(rest.substr(1));
			}
			out.value = Unquote(rest);
			return !out.name.empty();
		}

		bool ParseNumber(std::string_view text, f32& out) {
			if (!text.empty() && text.front() == '+') {
				text.remove_prefix(1);
			}
			if (text.empty()) {
				return false;
			}
			const char* end = text.data() + text.size();
			const std::from_chars_result result = ParseFloat(text.data(), end, out);
			return result.ec == std::errc{} && result.ptr == end;
		}

		bool ParseAmount(std::string_view value, bool signIsDelta, RichAmount& out) {
			if (value.empty()) {
				return false;
			}
			RichUnit unit = RichUnit::Pixels;
			std::string_view number = value;
			if (number.ends_with('%')) {
				unit = RichUnit::Percent;
				number.remove_suffix(1);
			} else if (number.ends_with("em")) {
				unit = RichUnit::Em;
				number.remove_suffix(2);
			} else if (number.ends_with("px")) {
				number.remove_suffix(2);
			} else if (signIsDelta && (number.front() == '+' || number.front() == '-')) {
				unit = RichUnit::Delta;
			}
			f32 parsed = 0.0f;
			if (!ParseNumber(number, parsed)) {
				return false;
			}
			out = {parsed, unit};
			return true;
		}

		bool ParseHexByte(std::string_view value, f32& out) {
			if (value.size() != 3 || value.front() != '#') {
				return false;
			}
			u32 parsed = 0;
			const std::from_chars_result result = std::from_chars(value.data() + 1, value.data() + 3, parsed, 16);
			if (result.ec != std::errc{} || result.ptr != value.data() + 3) {
				return false;
			}
			out = static_cast<f32>(parsed) / 255.0f;
			return true;
		}

		bool ParseIndex(std::string_view text, u32& out) {
			const char* end = text.data() + text.size();
			const std::from_chars_result result = std::from_chars(text.data(), end, out);
			return !text.empty() && result.ec == std::errc{} && result.ptr == end;
		}

		bool ReadAttributeValue(std::string_view body, size_t& at, std::string_view& out) {
			if (at >= body.size()) {
				return false;
			}
			const char quote = body[at];
			if (quote == '"' || quote == '\'') {
				const size_t close = body.find(quote, at + 1);
				if (close == std::string_view::npos) {
					return false;
				}
				out = body.substr(at + 1, close - at - 1);
				at = close + 1;
				return true;
			}
			const size_t end = std::min(body.find_first_of(" \t", at), body.size());
			out = body.substr(at, end - at);
			at = end;
			return true;
		}

		bool ParseSpriteTag(std::string_view body, SpriteTag& out) {
			constexpr std::string_view TagName = "sprite";
			size_t at = TagName.size();
			auto skipSpaces = [&]() {
				while (at < body.size() && (body[at] == ' ' || body[at] == '\t')) {
					++at;
				}
			};
			std::string_view main;
			skipSpaces();
			if (at < body.size() && body[at] == '=') {
				++at;
				skipSpaces();
				if (!ReadAttributeValue(body, at, main) || main.empty()) {
					return false;
				}
			}
			while (true) {
				skipSpaces();
				if (at >= body.size()) {
					break;
				}
				const size_t keyEnd = std::min(body.find_first_of("= \t", at), body.size());
				const std::string_view key = body.substr(at, keyEnd - at);
				at = keyEnd;
				skipSpaces();
				if (key.empty() || at >= body.size() || body[at] != '=') {
					return false;
				}
				++at;
				skipSpaces();
				std::string_view value;
				if (!ReadAttributeValue(body, at, value)) {
					return false;
				}
				if (SameName(key, "name") && !value.empty() && !out.byName) {
					out.name = value;
					out.byName = true;
				} else if (SameName(key, "index") && ParseIndex(value, out.index) && !out.byIndex) {
					out.byIndex = true;
				} else if (SameName(key, "tint") && (value == "0" || value == "1")) {
					out.tint = value == "1";
				} else if (SameName(key, "color") && ParseStyleColor(value, out.color)) {
					out.hasColor = true;
				} else {
					return false;
				}
			}
			if (!main.empty()) {
				if (!out.byName && !out.byIndex && ParseIndex(main, out.index)) {
					out.byIndex = true;
				} else {
					out.sheet = main;
				}
			}
			return out.byName != out.byIndex;
		}

		u32 FindSpriteIndex(const TextureAsset& sheet, const SpriteTag& tag) {
			if (tag.byIndex) {
				return tag.index < sheet.sprites.size() ? tag.index : NO_SPRITE;
			}
			for (size_t i = 0; i < sheet.sprites.size(); ++i) {
				if (sheet.sprites[i].name == tag.name) {
					return static_cast<u32>(i);
				}
			}
			return NO_SPRITE;
		}

		void WarnSprite(std::string_view what, std::string_view sheet) {
			static u64 warned[32] = {};
			static u32 next = 0;
			const u64 key = StringHash(what).GetValue() ^ (StringHash(sheet).GetValue() * 31u);
			if (std::find(std::begin(warned), std::end(warned), key) == std::end(warned)) {
				warned[next++ % std::size(warned)] = key;
				if (sheet.empty()) {
					SLT_LOG_WARN("UI", "<sprite {}> has no sprite sheet. Set text-sprites on the text (or name a sheet in the tag)", what);
				} else {
					SLT_LOG_WARN("UI", "<sprite {}> isn't in '{}' (shown as typed)", what, sheet);
				}
			}
		}

		bool SpriteShape(const TextureSprite& sprite, f32& aspect) {
			if (sprite.rect.size.x <= 0 || sprite.rect.size.y <= 0) {
				return false;
			}
			aspect = static_cast<f32>(sprite.rect.size.x) / static_cast<f32>(sprite.rect.size.y);
			return true;
		}

		u16 AddImage(RichText& rich, const RichImage& image) {
			const auto found = std::find(rich.images.begin(), rich.images.end(), image);
			if (found != rich.images.end()) {
				return static_cast<u16>(found - rich.images.begin());
			}
			if (rich.images.size() >= NO_RICH_IMAGE) {
				return NO_RICH_IMAGE;
			}
			rich.images.push_back(image);
			return static_cast<u16>(rich.images.size() - 1);
		}

		bool ParseEntry(TagKind kind, std::string_view value, const StyleVars& vars, TagEntry& out) {
			out.kind = kind;
			switch (kind) {
			case TagKind::Mark:
			case TagKind::Color:
				return ParseStyleColor(value, out.color);
			case TagKind::Alpha:
				return ParseHexByte(value, out.alpha);
			case TagKind::Size:
				return ParseAmount(value, true, out.amount);
			case TagKind::Spacing:
			case TagKind::LineHeight:
			case TagKind::Offset:
				return ParseAmount(value, false, out.amount);
			case TagKind::Monospace:
			case TagKind::Space:
				return ParseAmount(value, false, out.amount) && out.amount.value > 0.0f;
			case TagKind::Weight: {
				f32 weight = 0.0f;
				if (!ParseNumber(value, weight) || weight < 1.0f || weight > 1000.0f) {
					return false;
				}
				out.weight = static_cast<u16>(weight + 0.5f);
				return true;
			}
			case TagKind::Font:
				if (value.empty()) {
					return false;
				}
				out.fontKnown = ResolveFontName(value, &vars, out.font);
				return true;
			default:
				return true;
			}
		}

		bool SameLook(const RichSpan& a, const RichSpan& b) {
			return a.font == b.font && a.size == b.size && a.letterSpacing == b.letterSpacing && a.lineHeight == b.lineHeight &&
				   a.baselineShift == b.baselineShift && a.advance == b.advance && a.fontWeight == b.fontWeight && a.paint == b.paint &&
				   a.italic == b.italic && a.script == b.script && a.textCase == b.textCase && a.decoration == b.decoration &&
				   a.noBreak == b.noBreak && a.image == b.image;
		}

		void WarnIgnored(size_t index) {
			static u32 warned = 0;
			const u32 bit = 1u << index;
			if (!(warned & bit)) {
				warned |= bit;
				SLT_LOG_WARN("UI", "rich text tag <{}> isn't supported (content shown unstyled)", Ignored[index]);
			}
		}

		class Parser {
		public:
			Parser(const StyleVars& vars, Handle<TextureAsset> sprites, RichText& out)
				: _vars(vars), _sprites(sprites), _out(out) {}

			void Run(std::string_view source) {
				size_t literal = 0;
				size_t i = 0;
				while (i < source.size()) {
					if (source[i] != '<') {
						++i;
						continue;
					}
					if (_noParse) {
						if (source.size() - i >= 10 && SameName(source.substr(i, 10), "</noparse>")) {
							Append(source.substr(literal, i - literal));
							_noParse = false;
							i += 10;
							literal = i;
						} else {
							++i;
						}
						continue;
					}
					const size_t close = source.find_first_of("<>", i + 1);
					if (close == std::string_view::npos || source[close] != '>' || close - i > MAX_TAG) {
						++i;
						continue;
					}
					TagParts parts;
					if (!SplitTag(source.substr(i + 1, close - i - 1), parts)) {
						++i;
						continue;
					}
					Append(source.substr(literal, i - literal));
					literal = i;
					if (!Apply(parts)) {
						++i;
						continue;
					}
					FlushTagText();
					i = close + 1;
					literal = i;
				}
				Append(source.substr(literal));
			}
		private:
			const StyleVars& _vars;
			Handle<TextureAsset> _sprites;
			RichText& _out;
			Vector<TagEntry> _stack{GetMemoryResource(MemTag::UI)};
			bool _noParse = false;
			bool _dirty = true;
			std::string_view _tagText;
			bool _isolate = false;

			bool Apply(const TagParts& parts) {
				if (parts.closing) {
					if (SameName(parts.name, "noparse") || SameName(parts.name, "br")) {
						return true;
					}
					for (const NamedTag& tag : Tags) {
						if (SameName(parts.name, tag.name)) {
							Pop(tag.kind);
							return true;
						}
					}
					return IsIgnored(parts.name);
				}
				if (SameName(parts.name, "br")) {
					_tagText = "\n";
					return true;
				}
				if (SameName(parts.name, "noparse")) {
					_noParse = true;
					return true;
				}
				if (SameName(parts.name, "space")) {
					TagEntry entry;
					if (!ParseEntry(TagKind::Space, parts.value, _vars, entry)) {
						return false;
					}
					_stack.push_back(entry);
					_dirty = true;
					_tagText = " ";
					_isolate = true;
					return true;
				}
				if (SameName(parts.name, "sprite")) {
					return ApplySprite(parts.body);
				}
				for (const NamedTag& tag : Tags) {
					if (!SameName(parts.name, tag.name)) {
						continue;
					}
					if (tag.takesValue == parts.value.empty()) {
						return false;
					}
					TagEntry entry;
					if (!ParseEntry(tag.kind, parts.value, _vars, entry)) {
						return false;
					}
					_stack.push_back(entry);
					_dirty = true;
					return true;
				}
				return IsIgnored(parts.name);
			}

			bool ApplySprite(std::string_view body) {
				SpriteTag tag;
				if (!ParseSpriteTag(body, tag)) {
					return false;
				}
				const std::string_view what = Trim(body.substr(std::min<size_t>(body.size(), 6)));
				Handle<TextureAsset> sheet = _sprites;
				if (!tag.sheet.empty() && !ResolveSpritesName(tag.sheet, &_vars, sheet)) {
					return false;
				}
				const TextureAsset* texture = sheet.Get();
				if (!texture) {
					WarnSprite(what, {});
					return false;
				}
				const u32 sprite = FindSpriteIndex(*texture, tag);
				RichImage image;
				if (sprite == NO_SPRITE || !SpriteShape(texture->sprites[sprite], image.aspect)) {
					WarnSprite(what, texture->virtualPath);
					return false;
				}
				image.sheet = sheet;
				image.sprite = sprite;
				image.version = texture->version;
				image.color = tag.color;
				image.hasColor = tag.hasColor;
				image.tint = tag.tint;
				TagEntry entry;
				entry.kind = TagKind::Sprite;
				entry.image = AddImage(_out, image);
				if (entry.image == NO_RICH_IMAGE) {
					return false;
				}
				_stack.push_back(entry);
				_dirty = true;
				_tagText = ObjectReplacement;
				_isolate = true;
				return true;
			}

			bool IsIgnored(std::string_view name) {
				for (size_t i = 0; i < std::size(Ignored); ++i) {
					if (SameName(name, Ignored[i])) {
						WarnIgnored(i);
						return true;
					}
				}
				return false;
			}

			void Pop(TagKind kind) {
				for (size_t i = _stack.size(); i-- > 0;) {
					if (_stack[i].kind == kind) {
						_stack.erase(_stack.begin() + static_cast<i64>(i));
						_dirty = true;
						return;
					}
				}
			}

			void FlushTagText() {
				if (_tagText.empty()) {
					return;
				}
				Append(_tagText);
				_tagText = {};
				if (_isolate) {
					_stack.pop_back();
					_dirty = true;
					_isolate = false;
				}
			}

			RichSpan Fold() {
				RichSpan span;
				RichPaint paint;
				for (const TagEntry& entry : _stack) {
					switch (entry.kind) {
					case TagKind::Bold:
						span.fontWeight = 700;
						break;
					case TagKind::Italic:
						span.italic = true;
						break;
					case TagKind::Underline:
						span.decoration |= TextDecoration::Underline;
						break;
					case TagKind::Strike:
						span.decoration |= TextDecoration::Strikethrough;
						break;
					case TagKind::Mark:
						span.decoration |= TextDecoration::Mark;
						paint.mark = entry.color;
						break;
					case TagKind::Color:
						paint.color = entry.color;
						paint.hasColor = true;
						break;
					case TagKind::Alpha:
						paint.alpha = entry.alpha;
						paint.hasAlpha = true;
						break;
					case TagKind::Size:
						span.size = entry.amount;
						break;
					case TagKind::Font:
						if (entry.fontKnown) {
							span.font = entry.font;
						}
						break;
					case TagKind::Weight:
						span.fontWeight = entry.weight;
						break;
					case TagKind::Spacing:
						span.letterSpacing = entry.amount;
						break;
					case TagKind::LineHeight:
						span.lineHeight = entry.amount;
						break;
					case TagKind::Offset:
						span.baselineShift = entry.amount;
						break;
					case TagKind::Sub:
						span.script = TextScript::Sub;
						break;
					case TagKind::Super:
						span.script = TextScript::Super;
						break;
					case TagKind::Lower:
						span.textCase = TextCase::Lower;
						break;
					case TagKind::Upper:
						span.textCase = TextCase::Upper;
						break;
					case TagKind::SmallCaps:
						span.textCase = TextCase::SmallCaps;
						break;
					case TagKind::NoBreak:
						span.noBreak = true;
						break;
					case TagKind::Monospace:
						span.advance = entry.amount;
						break;
					case TagKind::Space:
						span.advance = entry.amount;
						span.noBreak = true;
						break;
					case TagKind::Sprite:
						span.image = entry.image;
						break;
					}
				}
				const auto found = std::find(_out.paints.begin(), _out.paints.end(), paint);
				span.paint = static_cast<u16>(found - _out.paints.begin());
				if (found == _out.paints.end()) {
					_out.paints.push_back(paint);
				}
				return span;
			}

			void Append(std::string_view text) {
				if (text.empty()) {
					return;
				}
				const u32 begin = static_cast<u32>(_out.display.size());
				if (_dirty || _out.spans.empty()) {
					RichSpan span = Fold();
					_dirty = false;
					if (_out.spans.empty() || !SameLook(_out.spans.back(), span) || _isolate) {
						span.begin = begin;
						span.end = begin;
						_out.spans.push_back(span);
					}
				}
				_out.display.append(text.begin(), text.end());
				_out.spans.back().end = static_cast<u32>(_out.display.size());
			}
		};

	} // anonymous namespace

	void ParseRichText(std::string_view source, const StyleVars& vars, Handle<TextureAsset> textSprites, RichText& out) {
		out.display.clear();
		out.spans.clear();
		out.paints.clear();
		out.images.clear();
		out.paints.push_back(RichPaint{});
		Parser(vars, textSprites, out).Run(source);
	}

	void PlainRichText(std::string_view source, RichText& out) {
		out.display.assign(source.begin(), source.end());
		out.spans.clear();
		out.paints.clear();
		out.images.clear();
		out.paints.push_back(RichPaint{});
		if (!source.empty()) {
			RichSpan span;
			span.end = static_cast<u32>(source.size());
			out.spans.push_back(span);
		}
	}

	namespace {

		bool MayStartCode(const SpriteCodeTable& table, char byte) {
			const u8 lead = static_cast<u8>(byte);
			return (table.leads[lead >> 6] & (u64{1} << (lead & 63))) != 0;
		}

		const SpriteCode* CodeAt(const SpriteCodeTable& table, std::string_view text, size_t at, size_t end) {
			const u8 lead = static_cast<u8>(text[at]);
			auto first = std::lower_bound(table.codes.begin(), table.codes.end(), lead,
										  [](const SpriteCode& code, u8 byte) { return static_cast<u8>(code.code.front()) < byte; });
			for (; first != table.codes.end() && static_cast<u8>(first->code.front()) == lead; ++first) {
				if (first->code.size() <= end - at && text.compare(at, first->code.size(), first->code) == 0) {
					return &*first;
				}
			}
			return nullptr;
		}

	} // anonymous namespace

	void BuildSpriteCodes(Handle<TextureAsset> sheet, SpriteCodeTable& out) {
		out.sheet = sheet;
		out.codes.clear();
		std::fill(std::begin(out.leads), std::end(out.leads), u64{0});
		const TextureAsset* texture = sheet.Get();
		out.version = texture ? texture->version : 0u;
		if (!texture) {
			return;
		}
		auto before = [](const SpriteCode& a, const SpriteCode& b) {
			if (a.code.front() != b.code.front()) {
				return static_cast<u8>(a.code.front()) < static_cast<u8>(b.code.front());
			}
			return a.code.size() > b.code.size();
		};
		for (size_t i = 0; i < texture->sprites.size(); ++i) {
			const TextureSprite& sprite = texture->sprites[i];
			f32 aspect = 1.0f;
			if (!sprite.code.empty() && SpriteShape(sprite, aspect)) {
				SpriteCode code{sprite.code, static_cast<u32>(i), aspect};
				const auto at = std::upper_bound(out.codes.begin(), out.codes.end(), code, before);
				out.codes.insert(at, std::move(code));
				const u8 lead = static_cast<u8>(sprite.code.front());
				out.leads[lead >> 6] |= u64{1} << (lead & 63);
			}
		}
	}

	bool HasSpriteCode(std::string_view text, const SpriteCodeTable& codes) {
		for (size_t at = 0; at < text.size(); ++at) {
			if (MayStartCode(codes, text[at]) && CodeAt(codes, text, at, text.size())) {
				return true;
			}
		}
		return false;
	}

	void ApplySpriteCodes(const SpriteCodeTable& codes, RichText& rich) {
		if (codes.codes.empty()) {
			return;
		}
		const std::string_view text(rich.display.data(), rich.display.size());
		Vector<RichSpan> spans{GetMemoryResource(MemTag::UI)};
		for (const RichSpan& span : rich.spans) {
			if (span.image != NO_RICH_IMAGE) {
				spans.push_back(span);
				continue;
			}
			u32 kept = span.begin;
			u32 at = span.begin;
			while (at < span.end) {
				const SpriteCode* code = MayStartCode(codes, text[at]) ? CodeAt(codes, text, at, span.end) : nullptr;
				if (!code) {
					++at;
					continue;
				}
				RichImage image;
				image.sheet = codes.sheet;
				image.sprite = code->sprite;
				image.version = codes.version;
				image.aspect = code->aspect;
				const u16 index = AddImage(rich, image);
				if (index == NO_RICH_IMAGE) {
					break;
				}
				if (at > kept) {
					RichSpan before = span;
					before.begin = kept;
					before.end = at;
					spans.push_back(before);
				}
				RichSpan picture = span;
				picture.begin = at;
				picture.end = at + static_cast<u32>(code->code.size());
				picture.image = index;
				spans.push_back(picture);
				at = picture.end;
				kept = at;
			}
			if (kept < span.end) {
				RichSpan after = span;
				after.begin = kept;
				spans.push_back(after);
			}
		}
		rich.spans = std::move(spans);
	}

	bool ImagesOutdated(const RichText& rich) {
		for (const RichImage& image : rich.images) {
			const TextureAsset* sheet = image.sheet.Get();
			if (!sheet || sheet->version != image.version) {
				return true;
			}
		}
		return false;
	}

	bool IsStyled(const RichText& rich) {
		const RichSpan plain;
		for (const RichSpan& span : rich.spans) {
			if (!SameLook(span, plain)) {
				return true;
			}
		}
		return false;
	}

	void ResolveRichRuns(const RichText& rich, const TextMetrics& base, f32 scale, Vector<TextRun>& out) {
		out.clear();
		auto relative = [scale](const RichAmount& amount, f32 fallback, f32 em) {
			switch (amount.unit) {
			case RichUnit::Pixels:
				return amount.value * scale;
			case RichUnit::Em:
				return amount.value * em;
			case RichUnit::Percent:
				return amount.value * 0.01f * em;
			case RichUnit::Delta:
				return fallback + amount.value * scale;
			default:
				return fallback;
			}
		};
		for (const RichSpan& span : rich.spans) {
			TextRun run;
			run.begin = span.begin;
			run.end = span.end;
			run.font = span.font.value_or(base.font);
			run.sizePx = std::max(1.0f, relative(span.size, base.sizePhysical, base.sizePhysical));
			run.letterSpacing = relative(span.letterSpacing, base.letterSpacing, run.sizePx);
			if (span.lineHeight.unit == RichUnit::Percent) {
				run.lineHeightScale = span.lineHeight.value * 0.01f;
			} else if (span.lineHeight.unit != RichUnit::None) {
				run.lineHeight = relative(span.lineHeight, 0.0f, run.sizePx);
			} else {
				run.lineHeight = base.lineHeightFactor > 0.0f ? base.lineHeightFactor * run.sizePx : base.lineHeight;
			}
			run.baselineShift = relative(span.baselineShift, 0.0f, run.sizePx);
			run.advance = relative(span.advance, 0.0f, run.sizePx);
			run.fontWeight = span.fontWeight != 0 ? span.fontWeight : base.fontWeight;
			run.fontStyle = span.italic ? FontStyle::Italic : base.fontStyle;
			run.paint = span.paint;
			run.script = span.script;
			run.textCase = span.textCase;
			run.decoration = span.decoration;
			run.noBreak = span.noBreak;
			if (span.image < rich.images.size()) {
				run.imageAspect = rich.images[span.image].aspect;
				run.image = span.image;
			}
			out.push_back(run);
		}
	}

	Color PaintColor(const RichPaint& paint, Color base) {
		Color color = paint.hasColor ? paint.color : base;
		if (paint.hasAlpha) {
			color.a = paint.alpha;
		}
		return color;
	}

	void CollectRichFonts(std::string_view source, Vector<std::string_view>& out) {
		bool noParse = false;
		for (size_t i = source.find('<'); i != std::string_view::npos; i = source.find('<', i + 1)) {
			const size_t close = source.find_first_of("<>", i + 1);
			if (close == std::string_view::npos || source[close] != '>' || close - i > MAX_TAG) {
				continue;
			}
			TagParts parts;
			if (!SplitTag(source.substr(i + 1, close - i - 1), parts)) {
				continue;
			}
			if (SameName(parts.name, "noparse")) {
				noParse = !parts.closing;
			} else if (!noParse && !parts.closing && SameName(parts.name, "font") && !parts.value.empty()) {
				out.push_back(AssetNameOf(parts.value));
			}
		}
	}

	void CollectRichSprites(std::string_view source, Vector<std::string_view>& out) {
		bool noParse = false;
		for (size_t i = source.find('<'); i != std::string_view::npos; i = source.find('<', i + 1)) {
			const size_t close = source.find_first_of("<>", i + 1);
			if (close == std::string_view::npos || source[close] != '>' || close - i > MAX_TAG) {
				continue;
			}
			TagParts parts;
			if (!SplitTag(source.substr(i + 1, close - i - 1), parts)) {
				continue;
			}
			SpriteTag tag;
			if (SameName(parts.name, "noparse")) {
				noParse = !parts.closing;
			} else if (!noParse && !parts.closing && SameName(parts.name, "sprite") && ParseSpriteTag(parts.body, tag) && !tag.sheet.empty()) {
				out.push_back(AssetNameOf(tag.sheet));
			}
		}
	}

} // namespace Shalltear::UI
