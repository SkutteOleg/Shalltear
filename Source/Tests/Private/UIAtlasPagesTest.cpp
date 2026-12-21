#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/UI/FontAsset.h"

#include "UI/AtlasPages.h"
#include "UI/VectorIconSystem.h"
#ifndef SHALLTEAR_SHARED
#include "UI/FreeTypeFontSystem.h"
#endif

#include <algorithm>
#include <cmath>
#include <deque>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

using namespace Shalltear;

namespace {

	class TestAtlas final : public UI::IAtlasBackend {
	public:
		struct Page {
			Vec2I size{};
			UI::AtlasFormat format = UI::AtlasFormat::R8;
			std::vector<u8> pixels;
			bool destroyed = false;
		};

		RHI::TextureHandle CreateAtlas(Vec2I size, UI::AtlasFormat format) override {
			++requests;
			if (!available) {
				return {};
			}
			pages.push_back({size, format, std::vector<u8>(static_cast<size_t>(size.x) * size.y * UI::AtlasBytesPerTexel(format), 0xAB), false});
			return RHI::TextureHandle{static_cast<u32>(pages.size()), 1};
		}

		void UpdateAtlas(RHI::TextureHandle atlas, RectI region, std::span<const u8> pixels) override {
			Page& page = At(atlas);
			EXPECT_FALSE(page.destroyed);
			ASSERT_GE(region.position.x, 0);
			ASSERT_GE(region.position.y, 0);
			ASSERT_LE(region.position.x + region.size.x, page.size.x);
			ASSERT_LE(region.position.y + region.size.y, page.size.y);
			const size_t texel = UI::AtlasBytesPerTexel(page.format);
			for (i32 y = 0; y < region.size.y; ++y) {
				const u8* row = pixels.data() + static_cast<size_t>(y) * region.size.x * texel;
				std::copy(row, row + static_cast<size_t>(region.size.x) * texel,
						  page.pixels.data() + (static_cast<size_t>(region.position.y + y) * page.size.x + region.position.x) * texel);
			}
		}

		void DestroyAtlas(RHI::TextureHandle atlas) override {
			Page& page = At(atlas);
			EXPECT_FALSE(page.destroyed);
			page.destroyed = true;
			std::fill(page.pixels.begin(), page.pixels.end(), u8{0xCD});
		}

		Page& At(RHI::TextureHandle atlas) { return pages.at(atlas.index - 1); }

		size_t Alive() const {
			return static_cast<size_t>(std::count_if(pages.begin(), pages.end(), [](const Page& page) { return !page.destroyed; }));
		}

		i32 LargestPage() const {
			i32 largest = 0;
			for (const Page& page : pages) {
				largest = std::max(largest, page.size.x);
			}
			return largest;
		}

		bool available = true;
		u32 requests = 0;
		std::deque<Page> pages;
	};

	constexpr Vec2I ImageSize{12, 12};
	constexpr i32 BASE_SIDE = 64;
	constexpr i32 LIMIT_SIDE = 256;
	constexpr i32 PAGE_PADDING = 2;

	UI::AtlasPages MakePages(TestAtlas& atlas) {
		return UI::AtlasPages({&atlas, UI::AtlasFormat::R8, {BASE_SIDE, BASE_SIDE}, LIMIT_SIDE, PAGE_PADDING});
	}

	bool AddImage(UI::AtlasPages& pages, Vec2I size = ImageSize, u8 value = 255) {
		const std::vector<u8> pixels(static_cast<size_t>(size.x) * size.y, value);
		UI::Rect uv;
		return pages.Add(size, pixels, uv);
	}

	void NextFrame(UI::AtlasPages& pages) {
		EXPECT_FALSE(pages.BeginFrame());
	}

	u32 FillPage(UI::AtlasPages& pages) {
		u32 added = 0;
		while (added < 1000 && AddImage(pages)) {
			++added;
		}
		return added;
	}

} // anonymous namespace

TEST(UIAtlasPagesTest, ImageGetsZeroedGutter) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	const std::vector<u8> pixels{1, 2, 3, 4, 5, 6};
	UI::Rect uv;
	ASSERT_TRUE(pages.Add({3, 2}, pixels, uv));
	TestAtlas::Page& page = atlas.At(pages.Newest());
	const i32 left = static_cast<i32>(std::lround(uv.x * BASE_SIDE));
	const i32 top = static_cast<i32>(std::lround(uv.y * BASE_SIDE));
	EXPECT_EQ(std::lround(uv.w * BASE_SIDE), 3);
	EXPECT_EQ(std::lround(uv.h * BASE_SIDE), 2);
	u32 sum = 0;
	for (i32 y = -PAGE_PADDING; y < 2 + PAGE_PADDING; ++y) {
		for (i32 x = -PAGE_PADDING; x < 3 + PAGE_PADDING; ++x) {
			const u8 texel = page.pixels[static_cast<size_t>(top + y) * BASE_SIDE + static_cast<size_t>(left + x)];
			const bool inside = x >= 0 && x < 3 && y >= 0 && y < 2;
			EXPECT_EQ(texel, inside ? pixels[static_cast<size_t>(y) * 3 + static_cast<size_t>(x)] : 0) << x << "," << y;
			sum += texel;
		}
	}
	EXPECT_EQ(sum, 21u);
}

TEST(UIAtlasPagesTest, DrawnPageOutlivesItsFill) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	NextFrame(pages);
	EXPECT_GE(FillPage(pages), 4u);
	const RHI::TextureHandle first = pages.Newest();
	const std::vector<u8> texels = atlas.At(first).pixels;
	for (u32 frame = 0; frame < 5; ++frame) {
		NextFrame(pages);
	}
	ASSERT_TRUE(pages.OpenPage(ImageSize, false));
	const RHI::TextureHandle second = pages.Newest();
	EXPECT_NE(second, first);
	EXPECT_EQ(atlas.At(second).size, (Vec2I{BASE_SIDE, BASE_SIDE}));
	for (u32 frame = 0; frame < 5; ++frame) {
		NextFrame(pages);
		AddImage(pages, ImageSize, 77);
		EXPECT_TRUE(pages.Touch(first)) << frame;
		UI::AtlasPage described;
		ASSERT_TRUE(pages.Describe(described));
		EXPECT_EQ(described.texture, second);
		EXPECT_EQ(described.livePages, 2u);
	}
	EXPECT_EQ(atlas.At(first).pixels, texels);
}

TEST(UIAtlasPagesTest, PageNoFrameDrawsDestroyed) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	FillPage(pages);
	const RHI::TextureHandle first = pages.Newest();
	NextFrame(pages);
	NextFrame(pages);
	ASSERT_TRUE(pages.OpenPage(ImageSize, false));
	NextFrame(pages);
	EXPECT_FALSE(atlas.At(first).destroyed);
	EXPECT_TRUE(pages.Touch(first));
	NextFrame(pages);
	EXPECT_FALSE(atlas.At(first).destroyed);
	NextFrame(pages);
	EXPECT_TRUE(atlas.At(first).destroyed);
	EXPECT_FALSE(pages.Touch(first));
	EXPECT_FALSE(atlas.At(pages.Newest()).destroyed);
	for (u32 frame = 0; frame < 5; ++frame) {
		NextFrame(pages);
	}
	EXPECT_EQ(atlas.Alive(), 1u);
}

TEST(UIAtlasPagesTest, PageFilledInItsFrameDoubles) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	FillPage(pages);
	NextFrame(pages);
	NextFrame(pages);
	std::vector<i32> sides;
	u32 images = 0;
	while (sides.size() < 10 && pages.OpenPage(ImageSize, !sides.empty())) {
		sides.push_back(atlas.At(pages.Newest()).size.x);
		images = FillPage(pages);
	}
	EXPECT_EQ(sides, (std::vector<i32>{BASE_SIDE, BASE_SIDE * 2, LIMIT_SIDE}));
	EXPECT_GE(images, 100u);
	NextFrame(pages);
}

TEST(UIAtlasPagesTest, FrameOpensFourPagesAtMost) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	FillPage(pages);
	for (u32 frame = 0; frame < 3; ++frame) {
		NextFrame(pages);
	}
	std::vector<RHI::TextureHandle> opened;
	while (opened.size() < 10 && pages.OpenPage(ImageSize, false)) {
		opened.push_back(pages.Newest());
		FillPage(pages);
	}
	EXPECT_EQ(opened.size(), 4u);
	EXPECT_EQ(atlas.At(opened.back()).size.x, LIMIT_SIDE);
	for (RHI::TextureHandle page : opened) {
		EXPECT_TRUE(pages.Touch(page));
	}
	EXPECT_EQ(atlas.Alive(), 5u);
	EXPECT_TRUE(pages.BeginFrame());
	EXPECT_EQ(atlas.Alive(), 4u);
	NextFrame(pages);
	EXPECT_TRUE(pages.OpenPage(ImageSize, false));
}

TEST(UIAtlasPagesTest, LargePageClosesAfterTwoFrames) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	NextFrame(pages);
	FillPage(pages);
	ASSERT_TRUE(pages.OpenPage(ImageSize, false));
	const RHI::TextureHandle large = pages.Newest();
	ASSERT_EQ(atlas.At(large).size.x, BASE_SIDE * 2);
	EXPECT_TRUE(AddImage(pages));
	NextFrame(pages);
	EXPECT_TRUE(AddImage(pages));
	NextFrame(pages);
	EXPECT_FALSE(AddImage(pages));
	ASSERT_TRUE(pages.OpenPage(ImageSize, false));
	EXPECT_EQ(atlas.At(pages.Newest()).size.x, BASE_SIDE);
	for (u32 frame = 0; frame < 3; ++frame) {
		NextFrame(pages);
	}
	EXPECT_TRUE(atlas.At(large).destroyed);
	EXPECT_EQ(atlas.Alive(), 1u);
}

TEST(UIAtlasPagesTest, OldestOfFourPagesGoes) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	std::vector<RHI::TextureHandle> opened;
	auto drawAll = [&] {
		for (RHI::TextureHandle page : opened) {
			pages.Touch(page);
		}
	};
	for (u32 page = 0; page < 5; ++page) {
		if (page > 0) {
			EXPECT_TRUE(pages.OpenPage(ImageSize, false));
		}
		FillPage(pages);
		opened.push_back(pages.Newest());
		if (page == 4) {
			break;
		}
		for (u32 frame = 0; frame < 3; ++frame) {
			NextFrame(pages);
			drawAll();
		}
	}
	EXPECT_FALSE(atlas.At(opened[0]).destroyed);
	EXPECT_FALSE(pages.Touch(opened[0]));
	for (u32 page = 1; page < 5; ++page) {
		EXPECT_TRUE(pages.Touch(opened[page])) << page;
	}
	NextFrame(pages);
	EXPECT_TRUE(atlas.At(opened[0]).destroyed);
	EXPECT_EQ(atlas.Alive(), 4u);
}

TEST(UIAtlasPagesTest, LargeImageGetsLargerPage) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	AddImage(pages);
	for (u32 frame = 0; frame < 3; ++frame) {
		NextFrame(pages);
	}
	const Vec2I large{100, 90};
	EXPECT_FALSE(AddImage(pages, large));
	EXPECT_TRUE(AddImage(pages));
	ASSERT_TRUE(pages.OpenPage(large, false));
	EXPECT_EQ(atlas.At(pages.Newest()).size.x, BASE_SIDE * 2);
	EXPECT_TRUE(AddImage(pages, large));

	const i32 widest = LIMIT_SIDE - PAGE_PADDING * 2 - 1;
	EXPECT_TRUE(pages.CanFit({widest, widest}));
	EXPECT_FALSE(pages.CanFit({widest + 1, 8}));
	EXPECT_FALSE(pages.CanFit({8, widest + 1}));
	ASSERT_TRUE(pages.OpenPage({widest, widest}, false));
	EXPECT_TRUE(AddImage(pages, {widest, widest}));
}

TEST(UIAtlasPagesTest, ResetRetiresPages) {
	TestAtlas atlas;
	UI::AtlasPages pages = MakePages(atlas);
	FillPage(pages);
	ASSERT_TRUE(pages.OpenPage(ImageSize, false));
	const RHI::TextureHandle newest = pages.Newest();
	pages.Reset();
	EXPECT_FALSE(pages.Touch(newest));
	EXPECT_EQ(atlas.Alive(), 2u);
	EXPECT_TRUE(AddImage(pages));
	NextFrame(pages);
	EXPECT_EQ(atlas.Alive(), 1u);
	EXPECT_FALSE(atlas.At(pages.Newest()).destroyed);
}

TEST(UIAtlasPagesTest, MissingDeviceAskedOncePerFrame) {
	TestAtlas atlas;
	atlas.available = false;
	UI::AtlasPages pages = MakePages(atlas);
	for (u32 frame = 1; frame <= 3; ++frame) {
		NextFrame(pages);
		for (u32 image = 0; image < 10; ++image) {
			EXPECT_FALSE(AddImage(pages));
			EXPECT_FALSE(pages.OpenPage(ImageSize, image > 0));
		}
		EXPECT_EQ(atlas.requests, frame);
	}
	EXPECT_FALSE(pages.Touch(pages.Newest()));
	UI::AtlasPage page;
	EXPECT_FALSE(pages.Describe(page));
	NextFrame(pages);
	atlas.available = true;
	EXPECT_TRUE(AddImage(pages));
}

TEST(UIAtlasPagesTest, TurnInsidePaintMovesNoIcon) {
	TestAtlas atlas;
	UI::VectorIconSystem::CreateInfo info;
	info.backend = &atlas;
	info.atlasSize = {128, 128};
	info.maxAtlasSize = 1024;
	UI::VectorIconSystem icons(info);
	VectorAsset square;
	square.viewSize = {16.0f, 16.0f};
	square.verbs = {VectorVerb::Move, VectorVerb::Line, VectorVerb::Line, VectorVerb::Line, VectorVerb::Close};
	square.points = {{0.0f, 0.0f}, {16.0f, 0.0f}, {16.0f, 16.0f}, {0.0f, 16.0f}};
	VectorShape shape;
	shape.verbCount = static_cast<u32>(square.verbs.size());
	shape.pointCount = static_cast<u32>(square.points.size());
	square.shapes.push_back(shape);
	square.slotDefaults.push_back(Color::White());

	std::mt19937 random(5);
	std::vector<Color32> shown;
	for (u32 frame = 0; frame < 150; ++frame) {
		for (u32 change = random() % 5; change > 0; --change) {
			shown.push_back(Color32(static_cast<u8>(random()), static_cast<u8>(random()), static_cast<u8>(random()), 255));
			if (shown.size() > 30) {
				shown.erase(shown.begin() + static_cast<std::ptrdiff_t>(random() % shown.size()));
			}
		}
		std::vector<UI::RasterizedIcon> drawn;
		for (size_t i = 0; i < shown.size(); ++i) {
			UI::IconQuery query;
			query.asset = Handle<VectorAsset>(&square);
			query.sizePx = 14.0f + static_cast<f32>(shown[i].r % 20);
			query.palette = UI::IconPalette::Tint(shown[i].ToColor());
			ASSERT_TRUE(icons.GetIcon(query, drawn.emplace_back())) << frame;
		}
		for (size_t i = 0; i < shown.size(); ++i) {
			const TestAtlas::Page& page = atlas.At(drawn[i].atlas);
			ASSERT_FALSE(page.destroyed);
			for (const Vec2 at : {Vec2{0.05f, 0.05f}, Vec2{0.5f, 0.5f}, Vec2{0.95f, 0.95f}}) {
				const i32 x = static_cast<i32>((drawn[i].uv.x + drawn[i].uv.w * at.x) * static_cast<f32>(page.size.x));
				const i32 y = static_cast<i32>((drawn[i].uv.y + drawn[i].uv.h * at.y) * static_cast<f32>(page.size.y));
				const u8* texel = page.pixels.data() + (static_cast<size_t>(y) * page.size.x + static_cast<size_t>(x)) * 4;
				ASSERT_EQ(Color32(texel[0], texel[1], texel[2], texel[3]), shown[i]) << "frame " << frame << " icon " << i;
			}
		}
		icons.EndFrame();
		EXPECT_LE(atlas.Alive(), 8u);
	}
	EXPECT_GE(icons.GetStats().pageTurns, 5u);
}

#ifndef SHALLTEAR_SHARED

namespace {

	std::filesystem::path FindFontFile() {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			const std::filesystem::path candidate = probe / "EngineAssets/Fonts/Inter/Inter-Regular.ttf";
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			const std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	str EncodeText(std::initializer_list<u32> codepoints) {
		str out;
		for (u32 codepoint : codepoints) {
			if (codepoint < 0x80) {
				out += static_cast<char>(codepoint);
			} else {
				out += static_cast<char>(0xC0 | (codepoint >> 6));
				out += static_cast<char>(0x80 | (codepoint & 0x3F));
			}
		}
		return out;
	}

	struct TextRig {
		static constexpr Vec2I Canvas{960, 640};
		static constexpr u32 WINDOW_COUNT = 2;

		TestAtlas atlas;
		UI::FreeTypeFontSystem fonts;
		std::deque<UI::Context> windows;
		UI::RenderList lists[WINDOW_COUNT];

		static UI::FreeTypeFontSystem::CreateInfo Info(TestAtlas& atlas, i32 side, i32 limit) {
			UI::FreeTypeFontSystem::CreateInfo info;
			info.backend = &atlas;
			info.atlasSize = {side, side};
			info.maxAtlasSize = limit;
			return info;
		}

		TextRig(i32 side, i32 limit)
			: fonts(Info(atlas, side, limit)) {
			UI::ContextDesc desc;
			desc.sizePx = Canvas;
			for (u32 window = 0; window < WINDOW_COUNT; ++window) {
				windows.emplace_back(desc, &fonts);
			}
		}

		void Frame() {
			fonts.BeginFrame();
			for (UI::Context& window : windows) {
				window.Update();
			}
			for (u32 window = 0; window < WINDOW_COUNT; ++window) {
				windows[window].BuildRenderList(lists[window]);
			}
		}

		std::vector<f32> Compose(u32 window) {
			std::vector<f32> canvas(static_cast<size_t>(Canvas.x) * Canvas.y, 0.5f);
			const UI::RenderList& list = lists[window];
			for (const UI::UICommand& command : list.commands) {
				const TestAtlas::Page& page = atlas.At(command.texture);
				EXPECT_FALSE(page.destroyed);
				for (u32 q = command.firstQuad; q < command.firstQuad + command.quadCount; ++q) {
					const UI::UIQuad& quad = list.quads[q];
					const i32 left = static_cast<i32>(std::lround(quad.rect.x));
					const i32 top = static_cast<i32>(std::lround(quad.rect.y));
					const i32 u = static_cast<i32>(std::lround(quad.uv.x * static_cast<f32>(page.size.x)));
					const i32 v = static_cast<i32>(std::lround(quad.uv.y * static_cast<f32>(page.size.y)));
					for (i32 y = 0; y < static_cast<i32>(std::lround(quad.rect.h)); ++y) {
						for (i32 x = 0; x < static_cast<i32>(std::lround(quad.rect.w)); ++x) {
							if (left + x < 0 || left + x >= Canvas.x || top + y < 0 || top + y >= Canvas.y) {
								continue;
							}
							const f32 coverage = static_cast<f32>(page.pixels[static_cast<size_t>(v + y) * page.size.x + static_cast<size_t>(u + x)]) / 255.0f;
							f32& texel = canvas[static_cast<size_t>(top + y) * Canvas.x + static_cast<size_t>(left + x)];
							texel += (quad.color0.r - texel) * coverage * quad.color0.a;
						}
					}
				}
			}
			return canvas;
		}
	};

	class GlyphPagesFixture : public ::testing::Test {
	protected:
		FontAsset* _font = nullptr;

		void SetUp() override {
			const std::filesystem::path path = FindFontFile();
			if (path.empty()) {
				GTEST_SKIP() << "Inter-Regular.ttf not found";
			}
			_font = New<FontAsset>(MemTag::Asset);
			ASSERT_TRUE(_font->Import(Path(path.generic_string())));
		}

		void TearDown() override {
			if (_font) {
				Delete(_font);
			}
		}

		UI::TextQuery Query(std::string_view text, f32 sizePx) const {
			UI::TextQuery query;
			query.font = Handle<FontAsset>(_font);
			query.sizePx = sizePx;
			query.utf8 = text;
			return query;
		}

		UI::ElementHandle AddLabel(UI::Context& context, f32 x, f32 y) const {
			UI::ElementHandle label = context.CreateElement();
			context.AppendChild(context.GetRoot(), label);
			UI::Style style;
			style.position = UI::Position::Absolute;
			style.left = UI::Length::Pixel(x);
			style.top = UI::Length::Pixel(y);
			context.SetStyle(label, style);
			return label;
		}

		std::vector<u8> TexelsOf(TestAtlas& atlas, const UI::ShapedRun& run) const {
			std::vector<u8> texels;
			const TestAtlas::Page& page = atlas.At(run.atlas);
			for (const auto* glyphs : {&run.glyphs, &run.outlineGlyphs}) {
				for (const UI::ShapedGlyph& glyph : *glyphs) {
					const i32 u = static_cast<i32>(std::lround(glyph.uv.x * static_cast<f32>(page.size.x)));
					const i32 v = static_cast<i32>(std::lround(glyph.uv.y * static_cast<f32>(page.size.y)));
					for (i32 y = 0; y < static_cast<i32>(glyph.rect.h); ++y) {
						const u8* row = page.pixels.data() + static_cast<size_t>(v + y) * page.size.x + static_cast<size_t>(u);
						texels.insert(texels.end(), row, row + static_cast<size_t>(glyph.rect.w));
					}
				}
			}
			return texels;
		}
	};

	constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

} // anonymous namespace

TEST_F(GlyphPagesFixture, SmallPagesDrawLikeRoomyOnes) {
	TextRig small(64, 2048);
	TextRig roomy(4096, 4096);
	struct Label {
		u32 window = 0;
		UI::ElementHandle element[2];
	};
	std::vector<Label> labels;
	for (u32 i = 0; i < 32; ++i) {
		Label label;
		label.window = i % 4 == 3 ? 1u : 0u;
		const f32 x = 8.0f + static_cast<f32>(i % 4) * 236.0f;
		const f32 y = 8.0f + static_cast<f32>(i / 4) * 78.0f;
		label.element[0] = AddLabel(small.windows[label.window], x, y);
		label.element[1] = AddLabel(roomy.windows[label.window], x, y);
		labels.push_back(label);
	}

	std::mt19937 random(11);
	auto pick = [&random](u32 count) { return static_cast<u32>(random() % count); };
	auto rewrite = [&](Label& label) {
		str text;
		const u32 length = 2 + pick(9);
		for (u32 i = 0; i < length; ++i) {
			switch (pick(4)) {
			case 0:
				text += EncodeText({0x410 + pick(64)});
				break;
			case 1:
				text += EncodeText({0x391 + pick(17)});
				break;
			default:
				text += Alphabet[pick(static_cast<u32>(Alphabet.size()))];
				break;
			}
		}
		const f32 px = 9.0f + static_cast<f32>(pick(30));
		const f32 outline = pick(3) == 0 ? 2.0f : 0.0f;
		TextRig* rigs[] = {&small, &roomy};
		for (u32 rig = 0; rig < 2; ++rig) {
			UI::Context& window = rigs[rig]->windows[label.window];
			UI::Style style = window.GetStyle(label.element[rig]);
			style.textOutlineWidth = outline;
			style.textOutlineColor = Color::Black();
			window.SetStyle(label.element[rig], style);
			window.SetText(label.element[rig], Handle<FontAsset>(_font), px, Color::White(), text);
		}
	};
	for (Label& label : labels) {
		rewrite(label);
	}

	u32 turns = 0;
	size_t mostAlive = 0;
	for (u32 frame = 0; frame < 200; ++frame) {
		const u32 changes = frame % 50 == 49 ? static_cast<u32>(labels.size()) : pick(4);
		for (u32 i = 0; i < changes; ++i) {
			rewrite(changes == labels.size() ? labels[i] : labels[pick(static_cast<u32>(labels.size()))]);
		}
		if (frame % 7 == 0) {
			const Label& label = labels[pick(static_cast<u32>(labels.size()))];
			const bool shown = pick(3) != 0;
			small.windows[label.window].SetVisible(label.element[0], shown);
			roomy.windows[label.window].SetVisible(label.element[1], shown);
		}
		const u32 before = small.fonts.GetAtlasGeneration();
		small.Frame();
		roomy.Frame();
		turns += small.fonts.GetAtlasGeneration() != before ? 1u : 0u;
		mostAlive = std::max(mostAlive, small.atlas.Alive());
		for (u32 window = 0; window < TextRig::WINDOW_COUNT; ++window) {
			ASSERT_TRUE(small.Compose(window) == roomy.Compose(window)) << "frame " << frame << " window " << window;
		}
	}
	EXPECT_EQ(roomy.fonts.GetAtlasGeneration(), 0u);
	EXPECT_GE(turns, 40u);
	EXPECT_GE(small.atlas.LargestPage(), 256);
	EXPECT_GE(mostAlive, 3u);
	EXPECT_LE(mostAlive, 12u);
}

TEST_F(GlyphPagesFixture, RunOutlivesItsPageTurn) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 128, 1024));
	fonts.BeginFrame();
	UI::ShapedRun run;
	ASSERT_TRUE(fonts.ShapeText(Query("Steady", 16.0f), run));
	ASSERT_EQ(run.glyphs.size(), 6u);
	const std::vector<u8> texels = TexelsOf(atlas, run);
	const u32 generation = fonts.GetAtlasGeneration();

	for (u32 frame = 0; frame < 60; ++frame) {
		fonts.BeginFrame();
		EXPECT_TRUE(fonts.TouchRun(run)) << frame;
		UI::ShapedRun other;
		ASSERT_TRUE(fonts.ShapeText(Query("Sphinx of quartz", 10.0f + static_cast<f32>(frame)), other));
		ASSERT_EQ(other.glyphs.size(), 14u) << frame;
		ASSERT_EQ(TexelsOf(atlas, run), texels) << frame;
	}
	EXPECT_GE(fonts.GetAtlasGeneration(), generation + 5);
	EXPECT_LE(atlas.Alive(), 6u);

	fonts.BeginFrame();
	fonts.BeginFrame();
	EXPECT_FALSE(fonts.TouchRun(run));
	EXPECT_TRUE(atlas.At(run.atlas).destroyed);
}

TEST_F(GlyphPagesFixture, StaticTextNotShapedAgain) {
	TextRig rig(128, 1024);
	UI::Context& window = rig.windows[0];
	for (u32 i = 0; i < 6; ++i) {
		window.SetText(AddLabel(window, 8.0f, static_cast<f32>(i) * 24.0f), Handle<FontAsset>(_font), 14.0f, Color::White(), "Static " + std::to_string(i));
	}
	const UI::ElementHandle changing = AddLabel(window, 8.0f, 300.0f);
	rig.Frame();

	u32 turns = 0;
	for (u32 frame = 0; frame < 40; ++frame) {
		window.SetText(changing, Handle<FontAsset>(_font), 12.0f + static_cast<f32>(frame), Color::White(), "Changing");
		const u32 before = rig.fonts.GetAtlasGeneration();
		rig.fonts.ResetTextStats();
		rig.Frame();
		EXPECT_LE(rig.fonts.GetTextStats().runsBuilt, 3u) << frame;
		turns += rig.fonts.GetAtlasGeneration() != before ? 1u : 0u;
		rig.fonts.ResetTextStats();
		rig.Frame();
		EXPECT_EQ(rig.fonts.GetTextStats().runsBuilt, 0u) << frame;
	}
	EXPECT_GE(turns, 4u);
}

TEST_F(GlyphPagesFixture, MeasuringOpensNoPage) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 128, 1024));
	fonts.BeginFrame();
	for (f32 px = 10.0f; px < 40.0f; px += 1.0f) {
		EXPECT_GT(fonts.MeasureText(Query(Alphabet, px)).x, 0.0f);
	}
	EXPECT_EQ(atlas.pages.size(), 1u);
	EXPECT_EQ(fonts.GetAtlasGeneration(), 0u);

	UI::ShapedRun sameFrame;
	ASSERT_TRUE(fonts.ShapeText(Query("Measured", 38.0f), sameFrame));
	EXPECT_EQ(sameFrame.glyphs.size(), 8u);
	EXPECT_EQ(atlas.pages.size(), 2u);
	fonts.BeginFrame();
	UI::ShapedRun laterFrame;
	ASSERT_TRUE(fonts.ShapeText(Query("Measured", 39.0f), laterFrame));
	EXPECT_EQ(laterFrame.glyphs.size(), 8u);
	EXPECT_EQ(atlas.pages.size(), 2u);

	TestAtlas other;
	UI::FreeTypeFontSystem reference(TextRig::Info(other, 1024, 1024));
	UI::ShapedRun expected;
	ASSERT_TRUE(reference.ShapeText(Query("Measured", 38.0f), expected));
	EXPECT_EQ(TexelsOf(atlas, sameFrame), TexelsOf(other, expected));
	ASSERT_TRUE(reference.ShapeText(Query("Measured", 39.0f), expected));
	EXPECT_EQ(TexelsOf(atlas, laterFrame), TexelsOf(other, expected));
}

TEST_F(GlyphPagesFixture, OldGlyphsJoinNewestPage) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 128, 1024));
	UI::TextQuery outlined = Query("Outlined", 16.0f);
	outlined.outlineWidth = 2.0f;
	fonts.BeginFrame();
	UI::ShapedRun before;
	ASSERT_TRUE(fonts.ShapeText(outlined, before));
	UI::ShapedRun filler;
	ASSERT_TRUE(fonts.ShapeText(Query(Alphabet, 20.0f), filler));
	ASSERT_EQ(atlas.pages.size(), 2u);

	fonts.BeginFrame();
	UI::ShapedRun after;
	ASSERT_TRUE(fonts.ShapeText(outlined, after));
	EXPECT_EQ(after.atlas, filler.atlas);
	EXPECT_EQ(after.glyphs.size(), 8u);
	EXPECT_EQ(after.outlineGlyphs.size(), 8u);
	EXPECT_EQ(TexelsOf(atlas, after), TexelsOf(atlas, before));
	EXPECT_EQ(atlas.pages.size(), 2u);
}

TEST_F(GlyphPagesFixture, TextPastLimitDrawsRest) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 64, 128));
	fonts.BeginFrame();
	UI::ShapedRun run;
	ASSERT_TRUE(fonts.ShapeText(Query(Alphabet, 40.0f), run));
	EXPECT_GE(run.glyphs.size(), 4u);
	EXPECT_LT(run.glyphs.size(), Alphabet.size());
	EXPECT_LE(atlas.pages.size(), 3u);
	const f32 width = run.extent.x;

	TestAtlas other;
	UI::FreeTypeFontSystem reference(TextRig::Info(other, 1024, 1024));
	ASSERT_TRUE(reference.ShapeText(Query(Alphabet, 40.0f), run));
	EXPECT_EQ(run.glyphs.size(), Alphabet.size());
	EXPECT_EQ(run.extent.x, width);
}

TEST_F(GlyphPagesFixture, OverfullFrameHeals) {
	TextRig small(64, 64);
	TextRig roomy(4096, 4096);
	TextRig* rigs[] = {&small, &roomy};
	std::vector<UI::ElementHandle> labels[2];
	for (u32 rig = 0; rig < 2; ++rig) {
		UI::Context& window = rigs[rig]->windows[0];
		for (u32 i = 0; i < 12; ++i) {
			labels[rig].push_back(AddLabel(window, 8.0f, static_cast<f32>(i) * 50.0f));
			window.SetText(labels[rig].back(), Handle<FontAsset>(_font), 20.0f + static_cast<f32>(i), Color::White(), "Label");
		}
		rigs[rig]->Frame();
	}
	EXPECT_FALSE(small.Compose(0) == roomy.Compose(0));
	EXPECT_LE(small.atlas.Alive(), 5u);

	for (u32 rig = 0; rig < 2; ++rig) {
		for (u32 i = 0; i + 2 < labels[rig].size(); ++i) {
			rigs[rig]->windows[0].SetVisible(labels[rig][i], false);
		}
		rigs[rig]->Frame();
	}
	EXPECT_TRUE(small.Compose(0) == roomy.Compose(0));
	small.fonts.ResetTextStats();
	small.Frame();
	small.Frame();
	EXPECT_EQ(small.fonts.GetTextStats().runsBuilt, 0u);
	EXPECT_TRUE(small.Compose(0) == roomy.Compose(0));
	EXPECT_LE(small.atlas.Alive(), 3u);
}

TEST_F(GlyphPagesFixture, PageTurnsFreeOldGlyphs) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 256, 1024));
	UI::ShapedRun run;
	size_t early = 0;
	for (u32 frame = 0; frame < 120; ++frame) {
		fonts.BeginFrame();
		ASSERT_TRUE(fonts.ShapeText(Query(Alphabet, 10.0f + static_cast<f32>(frame)), run));
		if (frame == 10) {
			fonts.BeginFrame();
			early = MemoryManager::GetBytesForTag(MemTag::UI);
		}
	}
	fonts.BeginFrame();
	EXPECT_LE(MemoryManager::GetBytesForTag(MemTag::UI), early + 64 * 1024);
	EXPECT_LE(atlas.Alive(), 4u);
}

TEST_F(GlyphPagesFixture, MeasuredGlyphsBounded) {
	for (const bool available : {true, false}) {
		TestAtlas atlas;
		atlas.available = available;
		UI::FreeTypeFontSystem::CreateInfo info = TextRig::Info(atlas, 64, 1024);
		info.maxGlyphs = 512;
		UI::FreeTypeFontSystem fonts(info);
		size_t early = 0;
		for (u32 frame = 0; frame < 120; ++frame) {
			fonts.BeginFrame();
			EXPECT_GT(fonts.MeasureText(Query(Alphabet, 10.0f + static_cast<f32>(frame))).x, 0.0f);
			if (frame == 20) {
				fonts.BeginFrame();
				early = MemoryManager::GetBytesForTag(MemTag::UI);
			}
		}
		fonts.BeginFrame();
		EXPECT_LE(MemoryManager::GetBytesForTag(MemTag::UI), early + 64 * 1024) << available;
	}
}

TEST_F(GlyphPagesFixture, FontReloadRetiresPages) {
	TestAtlas atlas;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 128, 1024));
	fonts.BeginFrame();
	UI::ShapedRun run;
	ASSERT_TRUE(fonts.ShapeText(Query("Reloaded", 16.0f), run));
	const u32 metrics = fonts.GetMetricsGeneration();
	++_font->version;
	fonts.BeginFrame();
	EXPECT_EQ(fonts.GetMetricsGeneration(), metrics + 1);
	EXPECT_FALSE(fonts.TouchRun(run));
	EXPECT_FALSE(atlas.At(run.atlas).destroyed);
	UI::ShapedRun again;
	ASSERT_TRUE(fonts.ShapeText(Query("Reloaded", 16.0f), again));
	EXPECT_NE(again.atlas, run.atlas);
	EXPECT_EQ(TexelsOf(atlas, again), TexelsOf(atlas, run));
	fonts.BeginFrame();
	EXPECT_TRUE(atlas.At(run.atlas).destroyed);
	EXPECT_EQ(atlas.Alive(), 1u);
}

TEST_F(GlyphPagesFixture, MissingDeviceMeasuresText) {
	TestAtlas atlas;
	atlas.available = false;
	UI::FreeTypeFontSystem fonts(TextRig::Info(atlas, 128, 1024));
	fonts.BeginFrame();
	UI::ShapedRun run;
	for (u32 i = 0; i < 5; ++i) {
		ASSERT_TRUE(fonts.ShapeText(Query("Headless", 16.0f + static_cast<f32>(i)), run));
		EXPECT_TRUE(run.glyphs.empty());
		EXPECT_EQ(run.caretStops.size(), 9u);
		EXPECT_GT(run.extent.x, 0.0f);
	}
	EXPECT_EQ(atlas.requests, 1u);
	EXPECT_EQ(fonts.GetAtlasGeneration(), 0u);
}

#endif
