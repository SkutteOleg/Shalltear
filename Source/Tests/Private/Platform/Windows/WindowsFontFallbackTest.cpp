#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "UI/SystemFontFallback.h"
#include "UI/TextClusters.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace Shalltear;

namespace {

	std::string FamilyOf(const UI::SystemFontFile* file) {
		FT_Library library = nullptr;
		if (!file || FT_Init_FreeType(&library) != 0) {
			return {};
		}
		std::string family;
		FT_Face face = nullptr;
		if (FT_New_Memory_Face(library, file->data, static_cast<FT_Long>(file->size), static_cast<FT_Long>(file->faceIndex), &face) == 0) {
			family = face->family_name ? face->family_name : "";
			FT_Done_Face(face);
		}
		FT_Done_FreeType(library);
		return family;
	}

	bool Installed(const char* file) {
		const char* windows = std::getenv("WINDIR");
		std::error_code ec;
		return windows && std::filesystem::exists(std::filesystem::path(windows) / "Fonts" / file, ec);
	}

} // anonymous namespace

TEST(WindowsFontFallbackTest, SelectorsPickSymbolAndEmojiFonts) {
	if (!Installed("seguisym.ttf") || !Installed("seguiemj.ttf")) {
		GTEST_SKIP() << "Segoe UI Symbol or Segoe UI Emoji isn't installed";
	}
	UI::SystemFontFallback fallback;
	for (const u32 codepoint : {0x2764u, 0x263Au, 0x2600u}) {
		EXPECT_EQ(FamilyOf(fallback.Find(codepoint, 400, false, UI::TEXT_SELECTOR)), "Segoe UI Symbol") << codepoint;
		EXPECT_EQ(FamilyOf(fallback.Find(codepoint, 400, false, UI::EMOJI_SELECTOR)), "Segoe UI Emoji") << codepoint;
	}
}

#endif
