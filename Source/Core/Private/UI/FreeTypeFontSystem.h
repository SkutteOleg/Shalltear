#pragma once

#include "UI/ColorBitmaps.h"
#include "UI/GlyphLayout.h"
#include "UI/SystemFontFallback.h"
#include "UI/TextClusters.h"
#include "UI/UIInternal.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_STROKER_H

#include <span>

namespace Shalltear::UI {

	class FreeTypeFontSystem final : public IFontSystem {
	public:
		struct CreateInfo {
			IAtlasBackend* backend = nullptr;
			Vec2I atlasSize = {1024, 1024};
			i32 glyphPadding = 2;
		};

		explicit FreeTypeFontSystem(const CreateInfo& createInfo);
		~FreeTypeFontSystem() override;
		FreeTypeFontSystem(const FreeTypeFontSystem&) = delete;
		FreeTypeFontSystem& operator=(const FreeTypeFontSystem&) = delete;

		bool ShapeText(const TextQuery& query, ShapedRun& out) override;
		Vec2 MeasureText(const TextQuery& query) override;
		f32 GetLineHeight(Handle<FontAsset> font, f32 sizePx) override;
		bool DescribeFont(Handle<FontAsset> font, FontFaceInfo& out) override;

		TextStats GetTextStats() const override { return _textStats; }
		void ResetTextStats() override { _textStats = {}; }

		bool GetAtlasPage(AtlasPage& out) const override {
			if (!_atlas.IsValid()) {
				return false;
			}
			out.texture = _atlas;
			out.size = _atlasSize;
			out.format = AtlasFormat::R8;
			out.entries = static_cast<u32>(_glyphs.size()) - _colorEntries;
			out.full = _shelf.full;
			return true;
		}
		bool GetColorAtlasPage(AtlasPage& out) const override {
			if (!_colorAtlas.IsValid()) {
				return false;
			}
			out.texture = _colorAtlas;
			out.size = _atlasSize;
			out.format = AtlasFormat::RGBA8;
			out.entries = _colorEntries;
			out.full = _colorShelf.full;
			return true;
		}
		u32 GetAtlasGeneration() const override { return _generation; }
		u32 GetMetricsGeneration() const override { return _metricsGeneration; }

		// frame start only, may clear page
		void SweepFonts();
		void ReclaimIfFull();
		void ForgetAtlasContents() { ClearPage(); }
	private:
		struct FontFace {
			FT_Face face = nullptr;
			Handle<FontAsset> asset;
			std::span<const u8> bytes;
			u32 faceIndex = 0;
			u32 version = 0;
			u32 slot = 0;
			u16 weight = 400;
			u16 unitsPerEm = 0;
			bool italic = false;
			bool system = false;
			bool colorLayers = false;
			bool layoutLoaded = false;
			bool outlineColorGlyphs = false;
			struct Axis {
				i32 index = -1;
				f32 min = 0.0f;
				f32 max = 0.0f;
			};
			Axis wght, ital, slnt, opsz;
			Vector<FT_Fixed> defaultCoords{GetMemoryResource(MemTag::UI)};
			Vector<FT_Fixed> appliedCoords{GetMemoryResource(MemTag::UI)};
			HashMap<u32, u32> charIndices{GetMemoryResource(MemTag::UI)};
			HashMap<u64, i32> kernings{GetMemoryResource(MemTag::UI)};
			GlyphSubstitution substitution;
			GlyphPositioning positioning;
			ColorBitmapTables bitmaps;
			// output px per strike px (1 when scalable)
			f32 strikeScale = 1.0f;
		};

		struct StyledFace {
			FontFace* face = nullptr;
			f32 weight = 400.0f;
			f32 ital = 0.0f;
			f32 slnt = 0.0f;
			bool embolden = false;
			bool regularAdvance = false;
			bool oblique = false;
		};

		static constexpr u32 CLUSTER_KEY = 0x80000000u;

		struct GlyphKey {
			u32 faceSlot = 0;
			// codepoint, or interned cluster with CLUSTER_KEY set
			u32 codepoint = 0;
			u16 sizePx = 0;
			u16 strokePx = 0;
			u16 weight = 400;
			FontStyle style = FontStyle::Normal;
			bool operator==(const GlyphKey&) const = default;
		};
		struct GlyphKeyHash {
			size_t operator()(const GlyphKey& key) const {
				u64 hash = ((static_cast<u64>(key.faceSlot) << 32) | key.codepoint) * 0x9E3779B97F4A7C15ull;
				hash ^= (static_cast<u64>(key.weight) << 33) | (static_cast<u64>(key.style) << 32) |
						(static_cast<u64>(key.sizePx) << 16) | key.strokePx;
				return static_cast<size_t>(hash * 0x100000001B3ull);
			}
		};

		struct GlyphEntry {
			i32 advance = 0;
			i32 bearingX = 0;
			i32 bearingY = 0;
			i32 width = 0;
			i32 height = 0;
			Rect uv{};
			u32 glyphIndex = 0;
			// face drawing glyph (a fallback when key's face lacks it)
			u32 faceSlot = 0;
			bool inAtlas = false;
			bool color = false;
		};

		// R8 coverage or RGBA8 premultiplied, tightly packed
		struct GlyphImage {
			Vector<u8> pixels{GetMemoryResource(MemTag::UI)};
			i32 width = 0;
			i32 height = 0;
			i32 bearingX = 0;
			i32 bearingY = 0;
			i32 advance = 0;
			bool color = false;

			void Clear() {
				pixels.clear();
				width = height = bearingX = bearingY = advance = 0;
				color = false;
			}
		};

		struct Shelf {
			i32 x = 1;
			i32 y = 1;
			i32 height = 0;
			bool full = false;
		};

		struct ClusterInfo {
			str bytes;
			Presentation presentation = Presentation::Text;
		};
		struct ClusterHash {
			using is_transparent = void;
			size_t operator()(std::string_view key) const { return std::hash<std::string_view>{}(key); }
		};

		FontFace* GetOrCreateFace(Handle<FontAsset> font);
		FontFace* GetOrCreateSystemFace(const SystemFontFile& file);
		bool OpenFace(FontFace& face, const u8* data, size_t size, u32 faceIndex);
		void CloseFace(FontFace& face);
		bool IsCurrent(const FontFace& face) const;
		FontFace* FaceForSlot(u32 slot);
		bool EnsureSize(FontFace& face, u16 sizePx);
		void ReadAxes(FontFace& face);
		StyledFace ResolveStyle(FontFace& family, u16 weight, FontStyle style);
		bool ApplyInstance(const StyledFace& styled, u16 sizePx);
		u32 GlyphIndexOf(FontFace& face, u32 codepoint);
		struct Drawn {
			u16 weight = 400;
			bool italic = false;
		};
		static Drawn DrawnOf(const StyledFace& styled, u16 weight);
		StyledFace ResolveOwner(FontFace& family, u16 weight, FontStyle style, u32 codepoint);
		bool FindInFallbacks(const FontAsset& font, u16 weight, FontStyle style, u32 codepoint, StyledFace& out);
		bool CollectFallbacks(const FontAsset& font, u16 weight, FontStyle style, std::span<const u32> codepoints, Presentation presentation);
		f32 KerningBetween(FontFace& primary, u16 sizePx, const GlyphEntry* previous, const GlyphEntry* current);
		GlyphEntry* GetOrCreateGlyph(FontFace& family, u16 weight, FontStyle style, u16 sizePx, u32 codepoint, u16 strokePx);
		GlyphEntry* InsertGlyph(const GlyphKey& key, const GlyphEntry& entry);
		bool PackAlloc(Shelf& shelf, RHI::TextureHandle page, i32 width, i32 height, i32& outX, i32& outY);
		bool PackImage(const GlyphImage& image, GlyphEntry& out);
		void ClearPage();

		void LoadLayout(FontFace& face);
		bool HasColorGlyph(FontFace& face, u32 glyphIndex);
		bool DrawsColor(FontFace& face, u32 glyphIndex);
		bool RasterizeGlyph(const StyledFace& styled, u16 sizePx, u32 glyphIndex, u16 strokePx, GlyphImage& out);
		bool RenderOutlineGlyph(const StyledFace& styled, u32 glyphIndex, u16 strokePx, GlyphImage& out);
		bool RasterizeOutline(const StyledFace& styled, u16 sizePx, u32 glyphIndex, u16 strokePx, GlyphImage& out);
		bool RasterizeColor(const StyledFace& styled, u16 sizePx, u32 glyphIndex, GlyphImage& out);
		static void DrawOver(GlyphImage& image, const GlyphImage& piece, i32 penX, i32 penY, Vector<u8>& scratch);
		i32 UnitsAdvance(FontFace& face, u32 glyphIndex);
		i32 BitmapAdvance(FontFace& face, u16 sizePx, u32 glyphIndex);
		u32 ClusterKey(std::string_view bytes, Presentation presentation);
		void ShapeCluster(FontFace& face, std::span<const u32> codepoints, Vector<LayoutGlyph>& out);
		bool FitsCluster(FontFace& face, std::span<const u32> codepoints, Presentation presentation, bool needPresented, bool needAll);
		StyledFace ResolveCluster(FontFace& family, u16 weight, FontStyle style, std::span<const u32> codepoints, Presentation presentation);
		GlyphEntry* GetOrCreateCluster(FontFace& family, u16 weight, FontStyle style, u16 sizePx, u32 key, u16 strokePx);
		f32 MetricScale(const FontFace& face) const { return face.strikeScale; }

		struct RunState {
			FontFace* family = nullptr;
			FontFace* styled = nullptr;
			u16 sizePx = 0;
			u16 smallSizePx = 0;
			u16 weight = 400;
			FontStyle style = FontStyle::Normal;
			f32 ascender = 0.0f;
			f32 descender = 0.0f;
			f32 lineHeight = 0.0f;
			f32 halfLeading = 0.0f;
			f32 letterSpacing = 0.0f;
			f32 baselineShift = 0.0f;
			f32 advance = 0.0f;
			f32 underlineOffset = 0.0f;
			f32 underlineThickness = 0.0f;
			f32 strikeOffset = 0.0f;
			f32 strikeThickness = 0.0f;
			u16 paint = 0;
			TextCase textCase = TextCase::Normal;
			TextDecoration decoration = TextDecoration::None;
			bool noBreak = false;
			f32 imageAspect = 0.0f;
			u16 image = 0;
		};
		bool PrepareRun(const TextQuery& query, const TextRun* desc, RunState& out);
	private:
		CreateInfo _config;
		FT_Library _library = nullptr;
		FT_Stroker _stroker = nullptr;

		SystemFontFallback _systemFallback;
		HashMap<u64, FontFace> _faces{GetMemoryResource(MemTag::UI)};
		HashMap<const SystemFontFile*, FontFace> _systemFaces{GetMemoryResource(MemTag::UI)};
		HashMap<u32, FontFace*> _faceSlots{GetMemoryResource(MemTag::UI)};
		u32 _nextSlot = 1;
		bool _fontsChanged = false;
		u32 _metricsGeneration = 0;
		Vector<Guid> _scratchVisited{GetMemoryResource(MemTag::UI)};
		Vector<FontFace*> _scratchCandidates{GetMemoryResource(MemTag::UI)};
		Vector<FT_Fixed> _scratchCoords{GetMemoryResource(MemTag::UI)};

		HashMap<GlyphKey, GlyphEntry, GlyphKeyHash> _glyphs{GetMemoryResource(MemTag::UI)};
		u32 _colorEntries = 0;

		HashMap<str, u32, ClusterHash, std::equal_to<>> _clusterIds{GetMemoryResource(MemTag::UI)};
		Vector<ClusterInfo> _clusters{GetMemoryResource(MemTag::UI)};
		Vector<StyledFace> _scratchOwners{GetMemoryResource(MemTag::UI)};
		Vector<u32> _scratchCodepoints{GetMemoryResource(MemTag::UI)};
		Vector<LayoutGlyph> _scratchLayout{GetMemoryResource(MemTag::UI)};
		Vector<GlyphPosition> _scratchPositions{GetMemoryResource(MemTag::UI)};
		GlyphImage _scratchImage;
		GlyphImage _scratchPiece;
		GlyphImage _scratchLayer;
		ColorBitmap _scratchStrike;
		ColorBitmap _scratchScaled;

		RHI::TextureHandle _atlas;
		RHI::TextureHandle _colorAtlas;
		bool _colorAtlasAttempted = false;
		Vec2I _atlasSize{};
		Shelf _shelf;
		Shelf _colorShelf;
		u32 _generation = 0;
		bool _reclaimedLast = false;
		bool _overflowLogged = false;
		bool _oversizeLogged = false;

		struct Pending {
			u32 codepoint = 0;
			u32 byteOffset = 0;
			GlyphEntry* entry = nullptr;
			u32 byteEnd = 0;
			u32 drawn = 0;
			u16 run = 0;
			u16 sizePx = 0;
			bool image = false;
		};
		Vector<Pending> _scratchLine{GetMemoryResource(MemTag::UI)};
		Vector<RunState> _scratchRuns{GetMemoryResource(MemTag::UI)};
		struct LineSpan {
			u32 glyphs = 0;
			u32 outlineGlyphs = 0;
			u32 colorGlyphs = 0;
			u32 caretStops = 0;
			u32 decorations = 0;
			u32 images = 0;
			f32 width = 0.0f;
		};
		Vector<LineSpan> _scratchSpans{GetMemoryResource(MemTag::UI)};
		ShapedRun _measureScratch;
		TextStats _textStats;

		bool Shape(const TextQuery& query, ShapedRun& out, bool emit);
		template <bool Styled>
		bool ShapeRuns(const TextQuery& query, ShapedRun& out, bool emit);
		Vector<u8> _scratchPixels{GetMemoryResource(MemTag::UI)};
	};

} // namespace Shalltear::UI
