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
			const str language = Platform::GetUserLanguage();
			if (!language.empty()) {
				::AFontMatcher_setLocales(impl->matcher, language.c_str());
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

		const SystemFontFile* Match(u32 codepoint, u16 weight, bool italic) {
			uint16_t text[2] = {};
			uint32_t length = 1;
			if (codepoint >= 0x10000) {
				text[0] = static_cast<uint16_t>(0xD800 + ((codepoint - 0x10000) >> 10));
				text[1] = static_cast<uint16_t>(0xDC00 + ((codepoint - 0x10000) & 0x3FF));
				length = 2;
			} else {
				text[0] = static_cast<uint16_t>(codepoint);
			}
			::AFontMatcher_setStyle(matcher, weight, italic);
			uint32_t run = 0;
			AFont* font = ::AFontMatcher_match(matcher, "sans-serif", text, length, &run);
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

	const SystemFontFile* SystemFontFallback::Find(u32 codepoint, u16 weight, bool italic) {
		if (!_attempted) {
			_attempted = true;
			_impl = Impl::Create();
		}
		if (!_impl) {
			return nullptr;
		}
		const u64 key = static_cast<u64>(codepoint) | (static_cast<u64>(weight) << 32) | (static_cast<u64>(italic ? 1 : 0) << 48);
		if (auto known = _impl->matches.find(key); known != _impl->matches.end()) {
			return known->second;
		}
		const SystemFontFile* found = _impl->Match(codepoint, weight, italic);
		_impl->matches.emplace(key, found);
		return found;
	}

} // namespace Shalltear::UI
