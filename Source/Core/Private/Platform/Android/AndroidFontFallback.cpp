#include "UI/SystemFontFallback.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Process.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"

#include <format>

#include <android/font.h>
#include <android/font_matcher.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H

namespace Shalltear::UI {

	namespace {

		struct MappedFile {
			void* data = nullptr;
			size_t size = 0;
		};

	} // anonymous namespace

	struct SystemFontFallback::Impl {
		AFontMatcher* matcher = nullptr;
		FT_Library freetype = nullptr;
		str locales;
		HashMap<u64, const SystemFontFile*> matches{GetMemoryResource(MemTag::UI)};
		HashMap<str, MappedFile*> files{GetMemoryResource(MemTag::UI)};
		HashMap<str, SystemFontFile*> faces{GetMemoryResource(MemTag::UI)};

		~Impl() {
			for (auto& [key, face] : faces) {
				Delete(face);
			}
			for (auto& [key, mapped] : files) {
				if (mapped->data) {
					::munmap(mapped->data, mapped->size);
				}
				Delete(mapped);
			}
			if (matcher) {
				::AFontMatcher_destroy(matcher);
			}
			if (freetype) {
				FT_Done_FreeType(freetype);
			}
		}

		static Impl* Create() {
			// a process with no app has no font map (the matcher crashes)
			if (!Android::GetVM()) {
				return nullptr;
			}
			Impl* impl = New<Impl>(MemTag::UI);
			impl->matcher = ::AFontMatcher_create();
			if (!impl->matcher || FT_Init_FreeType(&impl->freetype) != 0) {
				Delete(impl);
				return nullptr;
			}
			impl->locales = Platform::GetUserLanguage();
			if (!impl->locales.empty()) {
				::AFontMatcher_setLocales(impl->matcher, impl->locales.c_str());
			}
			return impl;
		}

		const MappedFile* Map(const str& path) {
			if (auto known = files.find(path); known != files.end()) {
				return known->second->data ? known->second : nullptr;
			}
			MappedFile* mapped = New<MappedFile>(MemTag::UI);
			files.emplace(path, mapped);
			const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
			if (descriptor < 0) {
				return nullptr;
			}
			struct stat status{};
			if (::fstat(descriptor, &status) == 0 && status.st_size > 0) {
				void* data = ::mmap(nullptr, static_cast<size_t>(status.st_size), PROT_READ, MAP_PRIVATE, descriptor, 0);
				if (data != MAP_FAILED) {
					mapped->data = data;
					mapped->size = static_cast<size_t>(status.st_size);
				}
			}
			::close(descriptor);
			return mapped->data ? mapped : nullptr;
		}

		// best font returned even when no font has codepoint
		bool Covers(const MappedFile& file, u32 faceIndex, u32 codepoint) {
			FT_Face face = nullptr;
			if (FT_New_Memory_Face(freetype, static_cast<const FT_Byte*>(file.data), static_cast<FT_Long>(file.size), static_cast<FT_Long>(faceIndex),
								   &face) != 0) {
				return false;
			}
			const bool covered = FT_Get_Char_Index(face, codepoint) != 0;
			FT_Done_Face(face);
			return covered;
		}

		bool DrawsColor(const MappedFile& file, u32 faceIndex, u32 codepoint) {
			FT_Face face = nullptr;
			if (FT_New_Memory_Face(freetype, static_cast<const FT_Byte*>(file.data), static_cast<FT_Long>(file.size), static_cast<FT_Long>(faceIndex),
								   &face) != 0) {
				return false;
			}
			FT_LayerIterator iterator{};
			FT_UInt layer = 0;
			FT_UInt color = 0;
			const FT_UInt glyph = FT_Get_Char_Index(face, codepoint);
			const bool drawn = glyph != 0 && FT_HAS_COLOR(face) &&
							   (face->num_fixed_sizes > 0 || FT_Get_Color_Glyph_Layer(face, glyph, &layer, &color, &iterator));
			FT_Done_Face(face);
			return drawn;
		}

		const SystemFontFile* Match(u32 codepoint, u16 weight, bool italic, u32 selector) {
			uint16_t text[3] = {};
			uint32_t length = 1;
			if (codepoint >= 0x10000) {
				text[0] = static_cast<uint16_t>(0xD800 + ((codepoint - 0x10000) >> 10));
				text[1] = static_cast<uint16_t>(0xDC00 + ((codepoint - 0x10000) & 0x3FF));
				length = 2;
			} else {
				text[0] = static_cast<uint16_t>(codepoint);
			}
			if (selector != 0) {
				text[length++] = static_cast<uint16_t>(selector);
			}
			::AFontMatcher_setStyle(matcher, weight, italic);
			if (selector == 0xFE0F) {
				::AFontMatcher_setLocales(matcher, "und-Zsye");
			}
			uint32_t run = 0;
			AFont* font = ::AFontMatcher_match(matcher, "sans-serif", text, length, &run);
			if (selector == 0xFE0F) {
				::AFontMatcher_setLocales(matcher, locales.empty() ? "" : locales.c_str());
			}
			if (!font) {
				return nullptr;
			}
			const str path = ::AFont_getFontFilePath(font);
			const u32 faceIndex = static_cast<u32>(::AFont_getCollectionIndex(font)) & 0xFFFFu;
			::AFont_close(font);
			const MappedFile* mapped = Map(path);
			if (!mapped || !Covers(*mapped, faceIndex, codepoint)) {
				return nullptr;
			}
			if (selector == 0xFE0F && !DrawsColor(*mapped, faceIndex, codepoint)) {
				// emoji with COLR v1 only (Android 13+) -> AOSP's sibling bitmap font
				const size_t dot = path.rfind('.');
				const str legacy = dot == str::npos ? path + "Legacy" : path.substr(0, dot) + "Legacy" + path.substr(dot);
				if (const MappedFile* bitmaps = Map(legacy); bitmaps && DrawsColor(*bitmaps, 0, codepoint)) {
					return FaceOf(legacy, 0, *bitmaps);
				}
			}
			return FaceOf(path, faceIndex, *mapped);
		}

		const SystemFontFile* FaceOf(const str& path, u32 faceIndex, const MappedFile& mapped) {
			const str key = std::format("{}#{}", path, faceIndex);
			if (auto known = faces.find(key); known != faces.end()) {
				return known->second;
			}
			SystemFontFile* face = New<SystemFontFile>(MemTag::UI);
			face->data = static_cast<const u8*>(mapped.data);
			face->size = mapped.size;
			face->faceIndex = faceIndex;
			faces.emplace(key, face);
			return face;
		}
	};

	SystemFontFallback::~SystemFontFallback() {
		if (_impl) {
			Delete(_impl);
		}
	}

	const SystemFontFile* SystemFontFallback::Find(u32 codepoint, u16 weight, bool italic, u32 presentationSelector) {
		if (!_attempted) {
			_attempted = true;
			_impl = Impl::Create();
		}
		if (!_impl) {
			return nullptr;
		}
		const u64 key = static_cast<u64>(codepoint) | (static_cast<u64>(weight) << 32) | (static_cast<u64>(italic ? 1 : 0) << 48) |
						(static_cast<u64>(presentationSelector & 0xFFu) << 49);
		if (auto known = _impl->matches.find(key); known != _impl->matches.end()) {
			return known->second;
		}
		const SystemFontFile* found = _impl->Match(codepoint, weight, italic, presentationSelector);
		_impl->matches.emplace(key, found);
		return found;
	}

} // namespace Shalltear::UI
