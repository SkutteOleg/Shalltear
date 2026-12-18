#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/UI/Font.h"
#include "Shalltear/Core/UI/Style.h"

#include <string_view>

namespace Shalltear::UI {

	struct TextMetrics;

	enum class RichUnit : u8 {
		None = 0,
		Pixels,
		Em,
		Percent,
		Delta
	};

	struct RichAmount {
		f32 value = 0.0f;
		RichUnit unit = RichUnit::None;

		bool operator==(const RichAmount&) const = default;
	};

	// colors in SRGB
	struct RichPaint {
		Color color{};
		f32 alpha = 1.0f;
		Color mark{};
		bool hasColor = false;
		bool hasAlpha = false;

		bool operator==(const RichPaint&) const = default;
	};

	inline constexpr u16 NO_RICH_IMAGE = 0xFFFF;

	inline constexpr std::string_view ObjectReplacement = "\xEF\xBF\xBC";

	struct RichImage {
		Handle<TextureAsset> sheet;
		// sheet's sprites idx, valid only while sheet->version == version (damn reimports)
		u32 sprite = 0;
		u32 version = 0;
		f32 aspect = 1.0f;
		Color color{};
		bool hasColor = false;
		bool tint = false;

		bool operator==(const RichImage&) const = default;
	};

	struct RichSpan {
		u32 begin = 0;
		u32 end = 0;
		u16 image = NO_RICH_IMAGE;
		StyleValue<Handle<FontAsset>> font;
		RichAmount size;
		RichAmount letterSpacing;
		RichAmount lineHeight;
		RichAmount baselineShift;
		RichAmount advance;
		u16 fontWeight = 0;
		u16 paint = 0;
		bool italic = false;
		TextScript script = TextScript::Baseline;
		TextCase textCase = TextCase::Normal;
		TextDecoration decoration = TextDecoration::None;
		bool noBreak = false;
	};

	struct RichText {
		String display{GetMemoryResource(MemTag::UI)};
		Vector<RichSpan> spans{GetMemoryResource(MemTag::UI)};
		Vector<RichPaint> paints{GetMemoryResource(MemTag::UI)};
		Vector<RichImage> images{GetMemoryResource(MemTag::UI)};
	};

	void ParseRichText(std::string_view source, const StyleVars& vars, Handle<TextureAsset> textSprites, RichText& out);

	void PlainRichText(std::string_view source, RichText& out);

	struct SpriteCode {
		str code;
		u32 sprite = 0;
		f32 aspect = 1.0f;
	};

	struct SpriteCodeTable {
		Handle<TextureAsset> sheet;
		u32 version = 0;
		Vector<SpriteCode> codes{GetMemoryResource(MemTag::UI)};
		u64 leads[4] = {};
	};

	void BuildSpriteCodes(Handle<TextureAsset> sheet, SpriteCodeTable& out);

	[[nodiscard]] bool HasSpriteCode(std::string_view text, const SpriteCodeTable& codes);

	void ApplySpriteCodes(const SpriteCodeTable& codes, RichText& rich);

	[[nodiscard]] bool ImagesOutdated(const RichText& rich);

	[[nodiscard]] bool IsStyled(const RichText& rich);

	void ResolveRichRuns(const RichText& rich, const TextMetrics& base, f32 scale, Vector<TextRun>& out);

	[[nodiscard]] Color PaintColor(const RichPaint& paint, Color base);

	// names of <font> tags, as views into source
	void CollectRichFonts(std::string_view source, Vector<std::string_view>& out);

	// sheet names of <sprite> tags, as views into source
	void CollectRichSprites(std::string_view source, Vector<std::string_view>& out);

} // namespace Shalltear::UI
