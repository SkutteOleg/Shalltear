#include "TestsPCH.h"

#include "UITestUtil.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/UI/FontAsset.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window.h"

#include "Shalltear/Editor/FontInspectorOps.h"
#include "Shalltear/Editor/UIDebugOps.h"

#ifndef SHALLTEAR_SHARED
#include "UI/FontPNG.h"
#include "UI/FreeTypeFontSystem.h"
#include "UI/OpenTypeTables.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <vector>

using namespace Shalltear;
using namespace UITest;

namespace {

	constexpr std::string_view Smile = "\xF0\x9F\x98\x80";
	constexpr std::string_view Grin = "\xF0\x9F\x98\x81";
	constexpr std::string_view Couple = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9";
	constexpr std::string_view ManSmile = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x98\x80";
	constexpr std::string_view SmileWoman = "\xF0\x9F\x98\x80\xE2\x80\x8D\xF0\x9F\x91\xA9";
	constexpr std::string_view Family = "\xF0\x9F\x91\xAA";
	constexpr std::string_view ThumbTone = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD";
	constexpr std::string_view WomanTone = "\xF0\x9F\x91\xA9\xF0\x9F\x8F\xBD";
	constexpr std::string_view Woman = "\xF0\x9F\x91\xA9";
	constexpr std::string_view Keycap = "#\xEF\xB8\x8F\xE2\x83\xA3";
	constexpr std::string_view Heart = "\xE2\x9D\xA4";
	constexpr std::string_view HeartEmoji = "\xE2\x9D\xA4\xEF\xB8\x8F";
	constexpr std::string_view HeartText = "\xE2\x9D\xA4\xEF\xB8\x8E";
	constexpr std::string_view CoupleWithSelector = "\xF0\x9F\x91\xA8\xEF\xB8\x8F\xE2\x80\x8D\xF0\x9F\x91\xA9";

	constexpr const char* FIXTURE_FONTS[] = {"Regular", "ColorLayers", "ColorBitmaps", "SbixBitmaps"};

	std::filesystem::path RepoFile(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	class ColorGlyphFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		bool _rendering = false;

		void SetUp() override {
			const std::filesystem::path fixtures = RepoFile("Source/Tests/Fixtures/Fonts");
			ASSERT_FALSE(fixtures.empty());
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_colorglyph_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");
			for (const char* name : FIXTURE_FONTS) {
				std::filesystem::copy_file(fixtures / (std::string(name) + ".ttf"), _root / "Assets" / (std::string(name) + ".ttf"));
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			FileSystem::Mount("engine", Path(RepoFile("EngineAssets").generic_string()));
			AssetDatabase::Initialize();
			if (_rendering) {
				WindowSystem::Initialize();
				RenderSystem::Initialize();
			}
			UISystem::Initialize();
			for (const char* name : FIXTURE_FONTS) {
				ASSERT_TRUE(AssetDatabase::EnsureAssetIdentity(FontPath(name)).IsValid()) << name;
			}
		}

		void TearDown() override {
			UISystem::Terminate();
			AssetDatabase::Terminate();
			if (_rendering) {
				RenderSystem::Terminate();
				WindowSystem::Terminate();
			}
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		static Path FontPath(std::string_view name) { return Path(std::format("project://Assets/{}.ttf", name)); }
		static Guid GuidOf(std::string_view name) { return AssetDatabase::LookupGuid(FontPath(name)); }

		static void Configure(std::string_view name, std::initializer_list<std::string_view> fallbacks, bool outline = false) {
			std::deque<str> ids;
			JSONValue list = JSONValue::MakeArray();
			for (std::string_view font : fallbacks) {
				list.Push(JSONValue::MakeString(ids.emplace_back(GuidOf(font).ToString())));
			}
			JSONValue settings = JSONValue::MakeObject();
			settings.AddMember("fallbacks", list);
			if (outline) {
				settings.AddMember("colorGlyphs", JSONValue::MakeString("outline"));
			}
			ASSERT_TRUE(AssetDatabase::WriteImporterSettings(FontPath(name), settings));
		}

		static FontAsset* Load(std::string_view name) {
			Asset* loaded = AssetDatabase::LoadAsset(FontPath(name));
			if (!loaded || loaded->GetAssetTypeId() != FontAsset::GetReflectType()->name) {
				if (loaded) {
					AssetDatabase::UnloadAsset(loaded);
				}
				return nullptr;
			}
			return static_cast<FontAsset*>(loaded);
		}

		static UI::TextQuery Query(FontAsset* font, std::string_view text, f32 sizePx = 100.0f) {
			UI::TextQuery query;
			query.font = Handle<FontAsset>(font);
			query.sizePx = sizePx;
			query.utf8 = text;
			return query;
		}

		static std::vector<u32> Stops(const UI::ShapedRun& run) {
			std::vector<u32> bytes;
			for (const UI::CaretStop& stop : run.caretStops) {
				bytes.push_back(stop.byteOffset);
			}
			return bytes;
		}
	};

	class ColorGlyphRenderFixture : public ColorGlyphFixture {
	protected:
		void SetUp() override {
			_rendering = true;
			ColorGlyphFixture::SetUp();
		}
	};

} // anonymous namespace

TEST_F(ColorGlyphFixture, ClusterIsOneCaretStop) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::ShapedRun run;
	const str text = std::format("I{}I", Couple);
	ASSERT_TRUE(UISystem::GetFontSystem()->ShapeText(Query(font, text), run));
	EXPECT_EQ(Stops(run), (std::vector<u32>{0, 1, 12, 13}));
	const str flags = std::format("I{}{}", Keycap, ThumbTone);
	ASSERT_TRUE(UISystem::GetFontSystem()->ShapeText(Query(font, flags), run));
	EXPECT_EQ(Stops(run), (std::vector<u32>{0, 1, 8, 16}));
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphFixture, IgnorablesTakeNoSpace) {
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::IFontSystem* fonts = UISystem::GetFontSystem();
	const f32 plain = fonts->MeasureText(Query(font, "II")).x;
	EXPECT_GT(plain, 0.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, "I\xE2\x80\x8BI")).x, plain);
	EXPECT_EQ(fonts->MeasureText(Query(font, "I\xC2\xADI")).x, plain);
	EXPECT_EQ(fonts->MeasureText(Query(font, "\xEF\xB8\x8FII")).x, plain);
	EXPECT_EQ(fonts->MeasureText(Query(font, "II\xF3\xA0\x80\x81")).x, plain);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphFixture, SequenceWidthFollowsLayoutTables) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::IFontSystem* fonts = UISystem::GetFontSystem();
	EXPECT_EQ(fonts->MeasureText(Query(font, Smile)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, Couple)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, Family)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, ThumbTone)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, Keycap)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, WomanTone)).x, 110.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, ManSmile)).x, 215.0f);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphFixture, BitmapFaceMeasuresFromAdvances) {
	FontAsset* font = Load("ColorBitmaps");
	ASSERT_NE(font, nullptr);
	UI::IFontSystem* fonts = UISystem::GetFontSystem();
	EXPECT_EQ(fonts->MeasureText(Query(font, Smile, 20.0f)).x, 22.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, Couple, 20.0f)).x, 22.0f);
	EXPECT_EQ(fonts->MeasureText(Query(font, CoupleWithSelector, 20.0f)).x, 22.0f);
	EXPECT_NEAR(fonts->GetLineHeight(Handle<FontAsset>(font), 64.0f), 64.0f, 2.0f);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphFixture, ColorGlyphsSettingImportsAndCooks) {
	Configure("ColorLayers", {}, true);
	FontAsset* font = Load("ColorLayers");
	ASSERT_NE(font, nullptr);
	EXPECT_EQ(font->colorGlyphs, ColorGlyphs::Outline);

	PakStringPool strings;
	Vector<u8> descriptorBytes{GetMemoryResource(MemTag::Debug)};
	Vector<u8> payloadBytes{GetMemoryResource(MemTag::Debug)};
	CookWriter descriptor(descriptorBytes, strings);
	CookWriter payload(payloadBytes, strings);
	ASSERT_TRUE(font->Cook(descriptor, payload));
	FontAsset* cooked = New<FontAsset>(MemTag::Asset);
	CookReader descriptorReader(descriptorBytes.data(), descriptorBytes.size());
	CookReader payloadReader(payloadBytes.data(), payloadBytes.size());
	EXPECT_TRUE(cooked->LoadCooked(descriptorReader, payloadReader));
	EXPECT_EQ(cooked->colorGlyphs, ColorGlyphs::Outline);
	Delete(cooked);
	AssetDatabase::UnloadAsset(font);

	FontAsset* plain = Load("ColorBitmaps");
	ASSERT_NE(plain, nullptr);
	EXPECT_EQ(plain->colorGlyphs, ColorGlyphs::Color);
	AssetDatabase::UnloadAsset(plain);
}

TEST_F(ColorGlyphFixture, InspectorApplyWritesColorGlyphs) {
	ASSERT_TRUE(FontInspectorOps::Apply(FontPath("ColorLayers"), {}, {}, SyntheticBoldSpacing::Widened, ColorGlyphs::Outline));
	FontAsset* font = Load("ColorLayers");
	ASSERT_NE(font, nullptr);
	EXPECT_EQ(font->colorGlyphs, ColorGlyphs::Outline);
	AssetDatabase::UnloadAsset(font);
	ASSERT_TRUE(FontInspectorOps::Apply(FontPath("ColorLayers"), {}, {}, SyntheticBoldSpacing::Widened, ColorGlyphs::Color));
	font = Load("ColorLayers");
	ASSERT_NE(font, nullptr);
	EXPECT_EQ(font->colorGlyphs, ColorGlyphs::Color);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphFixture, CaretStepsOverWholeCluster) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::ContextDesc desc;
	desc.sizePx = {400, 100};
	desc.contentScale = 1.0f;
	UI::Context ctx(desc, UISystem::GetFontSystem());
	UI::ElementHandle input = MakeChild(ctx, ctx.GetRoot(), FixedBox(380.0f, 60.0f));
	const str text = std::format("I{}I", Couple);
	ctx.SetText(input, Handle<FontAsset>(font), 32.0f, Color::White(), text);
	ctx.SetTextInput(input, true);
	ctx.Update();
	InputEvent down{};
	down.type = InputEventType::MouseDown;
	down.button = MouseButton::Left;
	down.mousePosPx = {5, 15};
	InputEvent up = down;
	up.type = InputEventType::MouseUp;
	ctx.InjectInput(down);
	ctx.InjectInput(up);
	ctx.Update();

	auto press = [&](Key key) {
		InputEvent event{};
		event.type = InputEventType::KeyDown;
		event.key = key;
		ctx.InjectInput(event);
		ctx.Update();
	};
	auto typeChar = [&](char32_t codepoint) {
		InputEvent event{};
		event.type = InputEventType::Text;
		event.codepoint = codepoint;
		ctx.InjectInput(event);
		ctx.Update();
	};
	press(Key::Home);
	press(Key::Right);
	press(Key::Right);
	typeChar(U'x');
	EXPECT_EQ(ctx.GetTextString(input), std::format("I{}xI", Couple));
	press(Key::Left);
	press(Key::Backspace);
	EXPECT_EQ(ctx.GetTextString(input), "IxI");
	ctx.SetTextString(input, std::format("I{}", Couple));
	ctx.Update();
	press(Key::Home);
	press(Key::Right);
	press(Key::Delete);
	EXPECT_EQ(ctx.GetTextString(input), "I");
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphRenderFixture, ColorGlyphsDrawWithTextAlphaOnly) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	Configure("Regular", {"ColorBitmaps"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	const UISurfaceId surface = UISystem::CreateSurface({200, 100});
	ASSERT_NE(surface, INVALID_UI_SURFACE);
	UI::Context* context = UISystem::GetSurfaceContext(surface);
	ASSERT_NE(context, nullptr);
	UI::Style rowStyle = FixedBox(200.0f, 100.0f);
	rowStyle.flexDirection = UI::FlexDirection::Row;
	const UI::ElementHandle row = MakeChild(*context, context->GetRoot(), rowStyle);
	const UI::ElementHandle solid = MakeChild(*context, row, FixedBox(100.0f, 100.0f));
	const UI::ElementHandle faded = MakeChild(*context, row, FixedBox(100.0f, 100.0f));
	context->SetText(solid, Handle<FontAsset>(font), 64.0f, Color(0.0f, 0.0f, 1.0f, 1.0f), std::format("I{}", Smile));
	context->SetText(faded, Handle<FontAsset>(font), 64.0f, Color(1.0f, 1.0f, 1.0f, 0.5f), Smile);
	UISystem::Update();
	RenderSystem::RenderAll();

	RHI::Device* device = RenderSystem::GetDevice();
	ASSERT_NE(device, nullptr);
	const Vec2I size = context->GetSize();
	ASSERT_EQ(size, Vec2I(200, 100));
	std::vector<u8> pixels(static_cast<size_t>(size.x) * static_cast<size_t>(size.y) * 4);
	device->ReadbackTexture(UISystem::GetSurfaceTexture(surface), {pixels.data(), pixels.size()});
	auto count = [&](i32 left, auto&& match) {
		u32 found = 0;
		for (i32 y = 0; y < size.y; ++y) {
			for (i32 x = left; x < left + 100; ++x) {
				found += match(&pixels[(static_cast<size_t>(y) * static_cast<size_t>(size.x) + static_cast<size_t>(x)) * 4]) ? 1u : 0u;
			}
		}
		return found;
	};
	auto near = [](const u8* texel, i32 r, i32 g, i32 b, i32 a) {
		return std::abs(texel[0] - r) <= 2 && std::abs(texel[1] - g) <= 2 && std::abs(texel[2] - b) <= 2 && std::abs(texel[3] - a) <= 2;
	};
	EXPECT_GE(count(0, [&](const u8* texel) { return near(texel, 200, 0, 0, 255); }), 60u * 60u);
	EXPECT_GT(count(0, [&](const u8* texel) { return near(texel, 0, 0, 255, 255); }), 0u);
	EXPECT_EQ(count(0, [](const u8* texel) { return texel[0] > 20 && texel[2] > 20; }), 0u);
	EXPECT_GE(count(100, [&](const u8* texel) { return near(texel, 100, 0, 0, 128); }), 60u * 60u);

	Vector<UIDebugOps::AtlasPageRow> pages{GetMemoryResource(MemTag::Editor)};
	UIDebugOps::BuildAtlasPages(pages);
	const auto colorPage = std::find_if(pages.begin(), pages.end(), [](const UIDebugOps::AtlasPageRow& page) { return page.name == "Color Glyphs"; });
	ASSERT_NE(colorPage, pages.end());
	EXPECT_EQ(colorPage->page.format, UI::AtlasFormat::RGBA8);
	EXPECT_GE(colorPage->page.entries, 1u);

	UISystem::DestroySurface(surface);
	AssetDatabase::UnloadAsset(font);
}

#ifndef SHALLTEAR_SHARED

namespace {

	class MemoryAtlas final : public UI::IAtlasBackend {
	public:
		struct Page {
			Vec2I size{};
			UI::AtlasFormat format = UI::AtlasFormat::R8;
			std::vector<u8> pixels;
		};

		RHI::TextureHandle CreateAtlas(Vec2I size, UI::AtlasFormat format) override {
			const u32 index = static_cast<u32>(pages.size()) + 1;
			pages[index] = {size, format, std::vector<u8>(static_cast<size_t>(size.x) * size.y * UI::AtlasBytesPerTexel(format), 0)};
			return RHI::TextureHandle{index, 1u};
		}

		void UpdateAtlas(RHI::TextureHandle atlas, RectI region, std::span<const u8> pixels) override {
			Page& page = pages[atlas.index];
			const u32 channels = UI::AtlasBytesPerTexel(page.format);
			for (i32 y = 0; y < region.size.y; ++y) {
				const u8* row = pixels.data() + static_cast<size_t>(y) * region.size.x * channels;
				std::copy(row, row + static_cast<size_t>(region.size.x) * channels,
						  page.pixels.data() + (static_cast<size_t>(region.position.y + y) * page.size.x + region.position.x) * channels);
			}
		}

		u32 Count(UI::AtlasFormat format) const {
			u32 count = 0;
			for (const auto& [index, page] : pages) {
				count += page.format == format ? 1u : 0u;
			}
			return count;
		}

		Color32 Texel(RHI::TextureHandle atlas, const UI::ShapedGlyph& glyph, f32 u, f32 v) const {
			const Page& page = pages.at(atlas.index);
			const i32 x = static_cast<i32>((glyph.uv.x + glyph.uv.w * u) * static_cast<f32>(page.size.x));
			const i32 y = static_cast<i32>((glyph.uv.y + glyph.uv.h * v) * static_cast<f32>(page.size.y));
			const u8* texel = page.pixels.data() + (static_cast<size_t>(y) * page.size.x + x) * UI::AtlasBytesPerTexel(page.format);
			if (page.format == UI::AtlasFormat::R8) {
				return Color32(255, 255, 255, texel[0]);
			}
			return Color32(texel[0], texel[1], texel[2], texel[3]);
		}

		std::map<u32, Page> pages;
	};

	class ColorGlyphSystemFixture : public ColorGlyphFixture {
	protected:
		MemoryAtlas _atlas;
		std::optional<UI::FreeTypeFontSystem> _fonts;

		void SetUp() override {
			ColorGlyphFixture::SetUp();
			MakeFonts({1024, 1024});
		}

		void TearDown() override {
			_fonts.reset();
			ColorGlyphFixture::TearDown();
		}

		void MakeFonts(Vec2I atlasSize) {
			_fonts.reset();
			_atlas.pages.clear();
			UI::FreeTypeFontSystem::CreateInfo info;
			info.backend = &_atlas;
			info.atlasSize = atlasSize;
			_fonts.emplace(info);
		}

		UI::ShapedRun Shape(FontAsset* font, std::string_view text, f32 sizePx = 100.0f, f32 outline = 0.0f) {
			UI::TextQuery query = Query(font, text, sizePx);
			query.outlineWidth = outline;
			UI::ShapedRun run;
			EXPECT_TRUE(_fonts->ShapeText(query, run));
			return run;
		}
	};

} // anonymous namespace

TEST_F(ColorGlyphSystemFixture, EmojiShapesIntoColorPage) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::AtlasPage page;
	EXPECT_FALSE(_fonts->GetColorAtlasPage(page));
	EXPECT_EQ(_atlas.Count(UI::AtlasFormat::RGBA8), 0u);

	const UI::ShapedRun run = Shape(font, std::format("I{}I", Smile));
	EXPECT_EQ(run.glyphs.size(), 2u);
	ASSERT_EQ(run.colorGlyphs.size(), 1u);
	EXPECT_TRUE(run.colorAtlas.IsValid());
	EXPECT_EQ(_atlas.Count(UI::AtlasFormat::RGBA8), 1u);
	ASSERT_TRUE(_fonts->GetColorAtlasPage(page));
	EXPECT_EQ(page.format, UI::AtlasFormat::RGBA8);
	EXPECT_EQ(page.entries, 1u);
	ASSERT_TRUE(_fonts->GetAtlasPage(page));
	EXPECT_EQ(page.entries, 1u);

	const UI::ShapedGlyph& glyph = run.colorGlyphs[0];
	EXPECT_NEAR(glyph.rect.w, 90.0f, 1.0f);
	EXPECT_NEAR(glyph.rect.h, 90.0f, 1.0f);
	const Color32 corner = _atlas.Texel(run.colorAtlas, glyph, 0.05f, 0.05f);
	EXPECT_EQ(corner, Color32(255, 0, 0, 255));
	const Color32 middle = _atlas.Texel(run.colorAtlas, glyph, 0.5f, 0.5f);
	EXPECT_EQ(middle, Color32(0, 0, 255, 255));
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, PresentationPicksFace) {
	Configure("Regular", {"ColorBitmaps", "ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::ShapedRun run = Shape(font, Heart);
	EXPECT_EQ(run.glyphs.size(), 1u);
	EXPECT_TRUE(run.colorGlyphs.empty());
	run = Shape(font, HeartText);
	EXPECT_EQ(run.glyphs.size(), 1u);
	EXPECT_TRUE(run.colorGlyphs.empty());
	run = Shape(font, HeartEmoji);
	EXPECT_TRUE(run.glyphs.empty());
	ASSERT_EQ(run.colorGlyphs.size(), 1u);
	EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.5f, 0.5f), Color32(200, 0, 0, 255));

	Configure("Regular", {"ColorLayers"});
	ASSERT_TRUE(AssetDatabase::ReimportAsset(FontPath("Regular")));
	run = Shape(font, HeartEmoji);
	ASSERT_EQ(run.colorGlyphs.size(), 1u);
	EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.5f, 0.5f), Color32(0, 255, 0, 255));
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, NearestStrikeAboveSizeDrawn) {
	FontAsset* font = Load("ColorBitmaps");
	ASSERT_NE(font, nullptr);
	const std::pair<f32, Color32> expected[] = {
		{12.0f, Color32(0, 200, 0, 255)}, {20.0f, Color32(0, 0, 200, 255)}, {64.0f, Color32(200, 0, 0, 255)}, {100.0f, Color32(200, 0, 0, 255)}};
	for (const auto& [size, color] : expected) {
		const UI::ShapedRun run = Shape(font, Smile, size);
		ASSERT_EQ(run.colorGlyphs.size(), 1u) << size;
		EXPECT_NEAR(run.colorGlyphs[0].rect.w, size, 1.0f) << size;
		EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.5f, 0.5f), color) << size;
		EXPECT_EQ(run.extent.x, std::round(size * 1.1f)) << size;
	}
	const UI::ShapedRun native = Shape(font, Smile, 64.0f);
	EXPECT_EQ(_atlas.Texel(native.colorAtlas, native.colorGlyphs[0], 1.5f / 64.0f, 1.5f / 64.0f), Color32(100, 0, 0, 128));
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, SbixDupeDrawsTarget) {
	Configure("Regular", {"SbixBitmaps"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	for (std::string_view text : {Smile, Grin}) {
		const UI::ShapedRun run = Shape(font, text, 40.0f);
		ASSERT_EQ(run.colorGlyphs.size(), 1u);
		EXPECT_EQ(run.colorGlyphs[0].rect.w, 40.0f);
		EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.5f, 0.5f), Color32(200, 0, 200, 255));
	}
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, OutlineModeKeepsBitmapsInColor) {
	Configure("ColorLayers", {}, true);
	Configure("ColorBitmaps", {}, true);
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::ShapedRun run = Shape(font, Smile);
	EXPECT_TRUE(run.colorGlyphs.empty());
	ASSERT_EQ(run.glyphs.size(), 1u);
	EXPECT_NEAR(run.glyphs[0].rect.w, 90.0f, 1.0f);
	EXPECT_EQ(_atlas.Texel(run.atlas, run.glyphs[0], 0.5f, 0.5f).a, 255);

	FontAsset* bitmaps = Load("ColorBitmaps");
	ASSERT_NE(bitmaps, nullptr);
	run = Shape(bitmaps, Smile, 64.0f);
	EXPECT_EQ(run.colorGlyphs.size(), 1u);
	AssetDatabase::UnloadAsset(bitmaps);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, MarkAttachmentRaisesTone) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	const UI::ShapedRun alone = Shape(font, Woman);
	const UI::ShapedRun toned = Shape(font, WomanTone);
	ASSERT_EQ(alone.colorGlyphs.size(), 1u);
	ASSERT_EQ(toned.colorGlyphs.size(), 1u);
	EXPECT_NEAR(alone.colorGlyphs[0].rect.h, 90.0f, 1.0f);
	EXPECT_NEAR(toned.colorGlyphs[0].rect.h, 125.0f, 1.0f);
	EXPECT_EQ(toned.colorGlyphs[0].rect.w, alone.colorGlyphs[0].rect.w);
	const UI::ShapedRun parts = Shape(font, ManSmile);
	ASSERT_EQ(parts.colorGlyphs.size(), 1u);
	EXPECT_NEAR(parts.colorGlyphs[0].rect.w, 195.0f, 1.0f);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, LigatureFromJoinerDrawn) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	const UI::ShapedRun run = Shape(font, SmileWoman);
	EXPECT_EQ(run.extent.x, 220.0f);
	ASSERT_EQ(run.colorGlyphs.size(), 1u);
	EXPECT_NEAR(run.colorGlyphs[0].rect.w, 200.0f, 1.0f);
	EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.05f, 0.5f), Color32(255, 0, 0, 255));
	EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.95f, 0.5f), Color32(0, 255, 0, 255));
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, ColorGlyphsTakeNoStroke) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	const UI::ShapedRun run = Shape(font, std::format("I{}", Smile), 100.0f, 4.0f);
	EXPECT_EQ(run.glyphs.size(), 1u);
	EXPECT_EQ(run.outlineGlyphs.size(), 1u);
	EXPECT_EQ(run.colorGlyphs.size(), 1u);
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, FullClusterTableStartsOver) {
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	UI::FreeTypeFontSystem::CreateInfo info;
	info.backend = &_atlas;
	info.maxClusters = 2;
	UI::FreeTypeFontSystem small(info);
	for (u32 round = 0; round < 3; ++round) {
		for (std::string_view text : {SmileWoman, WomanTone, HeartEmoji, ManSmile, SmileWoman}) {
			UI::ShapedRun run;
			ASSERT_TRUE(small.ShapeText(Query(font, text, 100.0f), run));
			const UI::ShapedRun expected = Shape(font, text);
			ASSERT_EQ(expected.colorGlyphs.size(), 1u);
			ASSERT_EQ(run.colorGlyphs.size(), 1u);
			EXPECT_EQ(run.colorGlyphs[0].rect.w, expected.colorGlyphs[0].rect.w);
			EXPECT_EQ(run.colorGlyphs[0].rect.h, expected.colorGlyphs[0].rect.h);
			for (const f32 at : {0.05f, 0.5f, 0.95f}) {
				EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], at, 0.5f), _atlas.Texel(expected.colorAtlas, expected.colorGlyphs[0], at, 0.5f));
			}
		}
	}
	AssetDatabase::UnloadAsset(font);
}

TEST_F(ColorGlyphSystemFixture, FullColorPageDropsNoGlyph) {
	MakeFonts({256, 256});
	Configure("Regular", {"ColorLayers"});
	FontAsset* font = Load("Regular");
	ASSERT_NE(font, nullptr);
	std::vector<std::pair<f32, UI::ShapedRun>> shown;
	for (f32 newest = 60.0f; newest < 110.0f; newest += 2.0f) {
		_fonts->BeginFrame();
		shown.emplace_back(newest, UI::ShapedRun{});
		if (shown.size() > 6) {
			shown.erase(shown.begin());
		}
		for (auto& [size, run] : shown) {
			if (size == newest || !_fonts->TouchRun(run)) {
				run = Shape(font, std::format("I{}", Smile), size);
			}
			ASSERT_EQ(run.glyphs.size(), 1u) << size;
			ASSERT_EQ(run.colorGlyphs.size(), 1u) << size;
		}
		for (const auto& [size, run] : shown) {
			EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.05f, 0.05f), Color32(255, 0, 0, 255)) << size;
			EXPECT_EQ(_atlas.Texel(run.colorAtlas, run.colorGlyphs[0], 0.5f, 0.5f), Color32(0, 0, 255, 255)) << size;
		}
	}
	EXPECT_GE(_atlas.Count(UI::AtlasFormat::RGBA8), 3u);
	EXPECT_EQ(_atlas.Count(UI::AtlasFormat::R8), 1u);
	UI::AtlasPage page;
	ASSERT_TRUE(_fonts->GetColorAtlasPage(page));
	EXPECT_GE(page.livePages, 2u);
	AssetDatabase::UnloadAsset(font);
}

namespace {

	struct ClusterCase {
		std::string_view text;
		std::vector<u32> ends;
		UI::Presentation presentation;
	};

	std::vector<UI::TextCluster> Clusters(std::string_view text, u32 limit) {
		std::vector<UI::TextCluster> clusters;
		for (u32 at = 0; at < limit; at = clusters.back().end) {
			clusters.push_back(UI::ScanCluster(text, at, limit));
		}
		return clusters;
	}

	std::vector<u32> Ends(const std::vector<UI::TextCluster>& clusters) {
		std::vector<u32> ends;
		for (const UI::TextCluster& cluster : clusters) {
			ends.push_back(cluster.end);
		}
		return ends;
	}

	std::string EncodeUTF8(u32 codepoint) {
		if (codepoint < 0x80) {
			return std::string(1, static_cast<char>(codepoint));
		}
		if (codepoint < 0x800) {
			return {static_cast<char>(0xC0 | (codepoint >> 6)), static_cast<char>(0x80 | (codepoint & 0x3F))};
		}
		if (codepoint < 0x10000) {
			return {static_cast<char>(0xE0 | (codepoint >> 12)), static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)),
					static_cast<char>(0x80 | (codepoint & 0x3F))};
		}
		return {static_cast<char>(0xF0 | (codepoint >> 18)), static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)),
				static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)), static_cast<char>(0x80 | (codepoint & 0x3F))};
	}

	struct TableBytes {
		std::vector<u8> bytes;

		TableBytes& U16(size_t value) {
			bytes.push_back(static_cast<u8>(value >> 8));
			bytes.push_back(static_cast<u8>(value));
			return *this;
		}

		TableBytes& Tag(std::string_view tag) {
			bytes.insert(bytes.end(), tag.begin(), tag.end());
			return *this;
		}

		TableBytes& Append(const TableBytes& other) {
			bytes.insert(bytes.end(), other.bytes.begin(), other.bytes.end());
			return *this;
		}
	};

	TableBytes LookupOf(u16 type, const TableBytes& subtable) {
		TableBytes lookup;
		lookup.U16(type).U16(0).U16(1).U16(8).Append(subtable);
		return lookup;
	}

	TableBytes MultipleSubstitution(u16 glyph, u16 first, u16 second) {
		TableBytes subtable;
		subtable.U16(1).U16(8).U16(1).U16(14).U16(1).U16(1).U16(glyph).U16(2).U16(first).U16(second);
		return subtable;
	}

	TableBytes NestedContext(u16 glyph, const std::vector<u16>& lookups) {
		TableBytes subtable;
		subtable.U16(3).U16(1).U16(lookups.size()).U16(8 + 4 * lookups.size());
		for (const u16 lookup : lookups) {
			subtable.U16(0).U16(lookup);
		}
		subtable.U16(1).U16(1).U16(glyph);
		return subtable;
	}

	std::vector<u8> SubstitutionTable(const std::vector<TableBytes>& lookups) {
		TableBytes table;
		const size_t features = 30;
		table.U16(1).U16(0).U16(10).U16(features).U16(features + 12 + 2 * lookups.size());
		table.U16(1).Tag("DFLT").U16(8).U16(4).U16(0).U16(0).U16(0xFFFF).U16(1).U16(0);
		table.U16(1).Tag("ccmp").U16(8).U16(0).U16(lookups.size());
		for (size_t i = 0; i < lookups.size(); ++i) {
			table.U16(i);
		}
		table.U16(lookups.size());
		size_t offset = 2 + 2 * lookups.size();
		for (const TableBytes& lookup : lookups) {
			table.U16(offset);
			offset += lookup.bytes.size();
		}
		for (const TableBytes& lookup : lookups) {
			table.Append(lookup);
		}
		return table.bytes;
	}

	std::vector<u8> FixtureFont(const char* name) {
		const std::filesystem::path path = RepoFile("Source/Tests/Fixtures/Fonts") / (std::string(name) + ".ttf");
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	std::vector<u8> TableOf(const std::vector<u8>& font, char a, char b, char c, char d) {
		const std::span<const u8> table = UI::OpenType::FindTable(font, 0, UI::OpenType::Tag(a, b, c, d));
		return {table.begin(), table.end()};
	}

	void PutU32(std::vector<u8>& bytes, size_t value) {
		for (int shift = 24; shift >= 0; shift -= 8) {
			bytes.push_back(static_cast<u8>(value >> shift));
		}
	}

	std::vector<u8> StoredPNG(i32 width, i32 height) {
		std::vector<u8> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
		auto chunk = [&](std::string_view type, const std::vector<u8>& data) {
			PutU32(png, data.size());
			png.insert(png.end(), type.begin(), type.end());
			png.insert(png.end(), data.begin(), data.end());
			PutU32(png, 0);
		};
		std::vector<u8> header;
		PutU32(header, static_cast<size_t>(width));
		PutU32(header, static_cast<size_t>(height));
		header.insert(header.end(), {8, 6, 0, 0, 0});
		chunk("IHDR", header);
		const size_t rowBytes = 1 + static_cast<size_t>(width) * 4;
		const size_t raw = rowBytes * static_cast<size_t>(height);
		std::vector<u8> deflated = {0x78, 0x01, 0x01, static_cast<u8>(raw), static_cast<u8>(raw >> 8), static_cast<u8>(~raw),
									static_cast<u8>(~raw >> 8)};
		for (size_t i = 0; i < raw; ++i) {
			deflated.push_back(i % rowBytes == 0 ? u8{0} : u8{255});
		}
		deflated.insert(deflated.end(), {0, 0, 0, 0});
		chunk("IDAT", deflated);
		chunk("IEND", {});
		return png;
	}

} // anonymous namespace

TEST(TextClusterTest, SequencesFollowEmojiRules) {
	const ClusterCase cases[] = {
		{"a", {1}, UI::Presentation::Text},
		{"\xC2\xA9", {2}, UI::Presentation::Text},
		{"\xC2\xA9\xEF\xB8\x8F", {5}, UI::Presentation::Emoji},
		{Heart, {3}, UI::Presentation::Text},
		{HeartEmoji, {6}, UI::Presentation::Emoji},
		{HeartText, {6}, UI::Presentation::Text},
		{Smile, {4}, UI::Presentation::Emoji},
		{"\xF0\x9F\x98\x80\xEF\xB8\x8E", {7}, UI::Presentation::Text},
		{Couple, {11}, UI::Presentation::Emoji},
		{ThumbTone, {8}, UI::Presentation::Emoji},
		{Keycap, {7}, UI::Presentation::Emoji},
		{"#", {1}, UI::Presentation::Text},
		{"#\xE2\x83\xA3", {4}, UI::Presentation::Emoji},
		{"\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8\xF0\x9F\x87\xAB", {8, 12}, UI::Presentation::Emoji},
		{"\xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xA2\xF3\xA0\x81\xA5\xF3\xA0\x81\xAE\xF3\xA0\x81\xA7\xF3\xA0\x81\xBF", {28}, UI::Presentation::Emoji},
		{"a\xE2\x80\x8D\x62", {4, 5}, UI::Presentation::Text},
		{"\xF0\x9F\x98\x80\xE2\x80\x8D\x61", {7, 8}, UI::Presentation::Emoji},
	};
	for (const ClusterCase& entry : cases) {
		const u32 limit = static_cast<u32>(entry.text.size());
		const std::vector<UI::TextCluster> clusters = Clusters(entry.text, limit);
		EXPECT_EQ(Ends(clusters), entry.ends) << entry.text;
		ASSERT_FALSE(clusters.empty());
		EXPECT_EQ(clusters.front().presentation, entry.presentation) << entry.text;
		u32 at = 0;
		for (const UI::TextCluster& cluster : clusters) {
			u32 next = 0;
			const u32 codepoint = UI::DecodeCodepoint(entry.text, at, limit, next);
			if (!UI::MayStartCluster(entry.text, codepoint, next, limit)) {
				EXPECT_EQ(cluster.codepoints, 1u) << entry.text;
				EXPECT_FALSE(cluster.complex) << entry.text;
			}
			at = cluster.end;
		}
	}
}

TEST(TextClusterTest, FastCheckCoversEveryStarter) {
	u32 skipped = 0;
	for (u32 codepoint = 0; codepoint <= 0x10FFFF; ++codepoint) {
		if (codepoint >= 0xD800 && codepoint <= 0xDFFF) {
			continue;
		}
		const std::string alone = EncodeUTF8(codepoint);
		const u32 next = static_cast<u32>(alone.size());
		for (const std::string& text : {alone, alone + "a"}) {
			const u32 limit = static_cast<u32>(text.size());
			if (UI::MayStartCluster(text, codepoint, next, limit)) {
				continue;
			}
			++skipped;
			const UI::TextCluster cluster = UI::ScanCluster(text, 0, limit);
			ASSERT_EQ(cluster.codepoints, 1u) << std::hex << codepoint;
			ASSERT_FALSE(cluster.complex) << std::hex << codepoint;
		}
	}
	EXPECT_GT(skipped, 100000u);
}

TEST(TextClusterTest, MalformedBytesStopAtLimit) {
	EXPECT_EQ(Ends(Clusters("\xFF\x61", 2)), (std::vector<u32>{1, 2}));
	EXPECT_EQ(Ends(Clusters("\xF0\x9F\x98", 3)), (std::vector<u32>{3}));
	EXPECT_EQ(Ends(Clusters("\xF0\x9F\x98\x80\xEF\xB8", 6)), (std::vector<u32>{4, 6}));
	EXPECT_EQ(Ends(Clusters(Couple, 4)), (std::vector<u32>{4}));
	EXPECT_EQ(Ends(Clusters(Couple, 7)), (std::vector<u32>{7}));
	const UI::TextCluster broken = UI::ScanCluster("\xFF", 0, 1);
	EXPECT_FALSE(broken.complex);
	EXPECT_EQ(broken.presentation, UI::Presentation::Text);
}

TEST(GlyphLayoutTest, NestedContextsStayWithinLimits) {
	std::vector<u16> fanOut(16, 1);
	fanOut.front() = 0;
	const std::vector<u8> growing = SubstitutionTable({LookupOf(2, MultipleSubstitution(1, 1, 1)), LookupOf(5, NestedContext(1, fanOut))});
	UI::GlyphSubstitution substitution;
	substitution.Load(growing, {});
	ASSERT_TRUE(substitution.HasLookups());
	Vector<UI::LayoutGlyph> glyphs{GetMemoryResource(MemTag::Debug)};
	glyphs.push_back({1, false});
	substitution.Apply(glyphs);
	EXPECT_GT(glyphs.size(), 8u);
	EXPECT_LE(glyphs.size(), 64u);
	EXPECT_TRUE(std::all_of(glyphs.begin(), glyphs.end(), [](const UI::LayoutGlyph& glyph) { return glyph.glyph == 1 && !glyph.ignorable; }));

	const std::vector<u8> looping = SubstitutionTable({LookupOf(5, NestedContext(1, {0}))});
	substitution.Load(looping, {});
	glyphs.assign(1, {1, false});
	substitution.Apply(glyphs);
	EXPECT_EQ(glyphs.size(), 1u);
}

TEST(GlyphLayoutTest, TruncatedTablesApplySafely) {
	const std::vector<u8> font = FixtureFont("ColorLayers");
	const std::vector<u8> gsub = TableOf(font, 'G', 'S', 'U', 'B');
	const std::vector<u8> gpos = TableOf(font, 'G', 'P', 'O', 'S');
	const std::vector<u8> gdef = TableOf(font, 'G', 'D', 'E', 'F');
	ASSERT_FALSE(gsub.empty());
	ASSERT_FALSE(gpos.empty());
	ASSERT_FALSE(gdef.empty());
	const u32 sequence[] = {16, 17, 19, 13, 6, 14, 4, 7, 5, 13, 6, 12, 14, 19};
	auto run = [&](const std::vector<u8>& substitutionBytes, const std::vector<u8>& positioningBytes, const std::vector<u8>& definitions) {
		UI::GlyphSubstitution substitution;
		UI::GlyphPositioning positioning;
		substitution.Load(substitutionBytes, definitions);
		positioning.Load(positioningBytes, definitions);
		Vector<UI::LayoutGlyph> glyphs{GetMemoryResource(MemTag::Debug)};
		for (const u32 glyph : sequence) {
			glyphs.push_back({glyph, glyph == 7});
		}
		substitution.Apply(glyphs);
		Vector<UI::GlyphPosition> positions{GetMemoryResource(MemTag::Debug)};
		positions.assign(glyphs.size(), UI::GlyphPosition{1100});
		positioning.Apply(glyphs, positions);
		return glyphs.size() <= 64 && positions.size() == glyphs.size();
	};
	ASSERT_TRUE(run(gsub, gpos, gdef));
	for (size_t length = 0; length < gsub.size(); ++length) {
		EXPECT_TRUE(run({gsub.begin(), gsub.begin() + static_cast<std::ptrdiff_t>(length)}, gpos, gdef)) << length;
	}
	for (size_t length = 0; length < gpos.size(); ++length) {
		EXPECT_TRUE(run(gsub, {gpos.begin(), gpos.begin() + static_cast<std::ptrdiff_t>(length)}, gdef)) << length;
	}
	for (size_t length = 0; length < gdef.size(); ++length) {
		EXPECT_TRUE(run(gsub, gpos, {gdef.begin(), gdef.begin() + static_cast<std::ptrdiff_t>(length)})) << length;
	}
}

TEST(ColorBitmapTest, DupeCycleDecodesNothing) {
	TableBytes sbix;
	sbix.U16(1).U16(1).U16(0).U16(1).U16(0).U16(12);
	sbix.U16(40).U16(72);
	for (const u16 offset : {20, 20, 30, 40}) {
		sbix.U16(0).U16(offset);
	}
	sbix.U16(0).U16(0).Tag("dupe").U16(2);
	sbix.U16(0).U16(0).Tag("dupe").U16(1);
	UI::ColorBitmapTables tables;
	tables.Load({}, {}, sbix.bytes, 3);
	ASSERT_TRUE(tables.HasStrikes());
	EXPECT_EQ(tables.PickPpem(16), 40);
	EXPECT_FALSE(tables.HasGlyph(1));
	UI::ColorBitmap bitmap;
	EXPECT_FALSE(tables.Decode(1, 40, bitmap));
	EXPECT_FALSE(tables.Decode(5, 40, bitmap));
}

TEST(ColorBitmapTest, ScalingAveragesPremultipliedTexels) {
	UI::ColorBitmap source;
	source.size = Vec2I(2, 2);
	source.ppem = 40;
	source.bearingX = 2;
	source.bearingY = 30;
	source.pixels.assign({200, 0, 0, 255, 0, 0, 200, 255, 0, 0, 0, 0, 100, 0, 0, 128});
	UI::ColorBitmap half;
	UI::ScaleColorBitmap(source, 0.5f, half);
	EXPECT_EQ(half.size, Vec2I(1, 1));
	EXPECT_EQ(half.ppem, 20);
	EXPECT_EQ(half.bearingX, 1);
	EXPECT_EQ(half.bearingY, 15);
	EXPECT_EQ(std::vector<u8>(half.pixels.begin(), half.pixels.end()), (std::vector<u8>{75, 0, 50, 160}));

	UI::ColorBitmap solid;
	solid.size = Vec2I(1, 1);
	solid.pixels.assign({100, 0, 0, 128});
	UI::ColorBitmap doubled;
	UI::ScaleColorBitmap(solid, 2.0f, doubled);
	EXPECT_EQ(doubled.size, Vec2I(2, 2));
	EXPECT_EQ(std::vector<u8>(doubled.pixels.begin(), doubled.pixels.end()),
			  (std::vector<u8>{100, 0, 0, 128, 100, 0, 0, 128, 100, 0, 0, 128, 100, 0, 0, 128}));
}

TEST(ColorBitmapTest, TruncatedTablesDecodeSafely) {
	const std::vector<u8> bitmaps = FixtureFont("ColorBitmaps");
	const std::vector<u8> cblc = TableOf(bitmaps, 'C', 'B', 'L', 'C');
	const std::vector<u8> cbdt = TableOf(bitmaps, 'C', 'B', 'D', 'T');
	const std::vector<u8> sbix = TableOf(FixtureFont("SbixBitmaps"), 's', 'b', 'i', 'x');
	ASSERT_FALSE(cblc.empty());
	ASSERT_FALSE(cbdt.empty());
	ASSERT_FALSE(sbix.empty());
	auto decodeAll = [](const std::vector<u8>& locations, const std::vector<u8>& data, const std::vector<u8>& images, u32 glyphCount) {
		UI::ColorBitmapTables tables;
		tables.Load(locations, data, images, glyphCount);
		u32 decoded = 0;
		UI::ColorBitmap bitmap;
		for (const u16 size : {12, 20, 40, 64, 100}) {
			const u16 ppem = tables.PickPpem(size);
			for (u32 glyph = 0; glyph < glyphCount + 2; ++glyph) {
				decoded += tables.Decode(glyph, ppem, bitmap) ? 1u : 0u;
			}
		}
		return decoded;
	};
	EXPECT_EQ(decodeAll(cblc, cbdt, {}, 8), 25u);
	EXPECT_EQ(decodeAll({}, {}, sbix, 4), 10u);
	for (size_t length = 0; length < cblc.size(); ++length) {
		EXPECT_LE(decodeAll({cblc.begin(), cblc.begin() + static_cast<std::ptrdiff_t>(length)}, cbdt, {}, 8), 25u) << length;
	}
	for (size_t length = 0; length < cbdt.size(); ++length) {
		EXPECT_LE(decodeAll(cblc, {cbdt.begin(), cbdt.begin() + static_cast<std::ptrdiff_t>(length)}, {}, 8), 25u) << length;
	}
	for (size_t length = 0; length < sbix.size(); ++length) {
		EXPECT_LE(decodeAll({}, {}, {sbix.begin(), sbix.begin() + static_cast<std::ptrdiff_t>(length)}, 4), 10u) << length;
	}
}

TEST(ColorBitmapTest, OversizedImagesRefused) {
	Vector<u8> pixels{GetMemoryResource(MemTag::Debug)};
	Vec2I size;
	ASSERT_TRUE(UI::DecodeFontPNG(StoredPNG(UI::MAX_FONT_PNG_SIDE, 1), pixels, size));
	EXPECT_EQ(size, Vec2I(UI::MAX_FONT_PNG_SIDE, 1));
	EXPECT_EQ(pixels.size(), static_cast<size_t>(UI::MAX_FONT_PNG_SIDE) * 4);
	EXPECT_FALSE(UI::DecodeFontPNG(StoredPNG(UI::MAX_FONT_PNG_SIDE + 1, 1), pixels, size));
	EXPECT_FALSE(UI::DecodeFontPNG(StoredPNG(1, UI::MAX_FONT_PNG_SIDE + 1), pixels, size));
}

#endif
