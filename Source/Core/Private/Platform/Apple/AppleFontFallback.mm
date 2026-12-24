#include "UI/SystemFontFallback.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Memory.h"

#import <CoreFoundation/CoreFoundation.h>
#import <CoreText/CoreText.h>

#include <format>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Shalltear::UI {

	namespace {

		struct MappedFile {
			void* data = nullptr;
			size_t size = 0;
		};

		CGFloat ToCoreTextWeight(u16 weight) {
			if (weight <= 150) {
				return -0.8;
			}
			if (weight <= 250) {
				return -0.6;
			}
			if (weight <= 350) {
				return -0.4;
			}
			if (weight <= 450) {
				return 0.0;
			}
			if (weight <= 550) {
				return 0.23;
			}
			if (weight <= 650) {
				return 0.3;
			}
			if (weight <= 750) {
				return 0.4;
			}
			if (weight <= 850) {
				return 0.56;
			}
			return 0.62;
		}

		str CopyCoreFoundationString(CFStringRef string) {
			if (!string) {
				return {};
			}
			const CFIndex length = CFStringGetLength(string);
			const CFIndex maxBytes = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
			str out(static_cast<size_t>(maxBytes), '\0');
			if (!CFStringGetCString(string, out.data(), maxBytes, kCFStringEncodingUTF8)) {
				return {};
			}
			out.resize(std::strlen(out.c_str()));
			return out;
		}

	} // anonymous namespace

	struct SystemFontFallback::Impl {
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

		const SystemFontFile* FaceOf(const str& path, u32 faceIndex) {
			const str key = std::format("{}#{}", path, faceIndex);
			if (auto known = faces.find(key); known != faces.end()) {
				return known->second;
			}
			const MappedFile* mapped = Map(path);
			if (!mapped) {
				return nullptr;
			}
			SystemFontFile* face = New<SystemFontFile>(MemTag::UI);
			face->data = static_cast<const u8*>(mapped->data);
			face->size = mapped->size;
			face->faceIndex = faceIndex;
			faces.emplace(key, face);
			return face;
		}

		const SystemFontFile* Match(u32 codepoint, u16 weight, bool italic, u32 selector) {
			UniChar chars[3];
			CFIndex baseCount = 0;
			if (codepoint <= 0xFFFFu) {
				chars[0] = static_cast<UniChar>(codepoint);
				baseCount = 1;
			} else if (codepoint <= 0x10FFFFu) {
				const u32 shifted = codepoint - 0x10000u;
				chars[0] = static_cast<UniChar>(0xD800u + (shifted >> 10));
				chars[1] = static_cast<UniChar>(0xDC00u + (shifted & 0x3FFu));
				baseCount = 2;
			} else {
				return nullptr;
			}
			CFIndex charCount = baseCount;
			if (selector != 0 && selector <= 0xFFFFu) {
				chars[charCount++] = static_cast<UniChar>(selector);
			}

			CFStringRef sample = CFStringCreateWithCharacters(kCFAllocatorDefault, chars, charCount);
			if (!sample) {
				return nullptr;
			}

			const CGFloat ctWeight = ToCoreTextWeight(weight);
			CFNumberRef weightNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberCGFloatType, &ctWeight);
			const CTFontSymbolicTraits symbolic = italic ? kCTFontTraitItalic : 0;
			CFNumberRef symbolicNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &symbolic);

			const void* traitKeys[] = {kCTFontWeightTrait, kCTFontSymbolicTrait};
			const void* traitVals[] = {weightNum, symbolicNum};
			CFDictionaryRef traits = CFDictionaryCreate(
				kCFAllocatorDefault, traitKeys, traitVals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			CFRelease(weightNum);
			CFRelease(symbolicNum);

			const void* attrKeys[] = {kCTFontTraitsAttribute};
			const void* attrVals[] = {traits};
			CFDictionaryRef attrs = CFDictionaryCreate(
				kCFAllocatorDefault, attrKeys, attrVals, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			CFRelease(traits);

			CTFontDescriptorRef baseDesc = CTFontDescriptorCreateWithAttributes(attrs);
			CFRelease(attrs);
			CTFontRef baseFont = CTFontCreateWithFontDescriptor(baseDesc, 16.0, nullptr);
			CFRelease(baseDesc);

			const SystemFontFile* found = nullptr;
			if (baseFont) {
				CTFontRef matched = CTFontCreateForString(baseFont, sample, CFRangeMake(0, charCount));
				CFRelease(baseFont);
				if (matched) {
					CGGlyph glyphs[2] = {};
					CFCharacterSetRef charset = CTFontCopyCharacterSet(matched);
					const bool hasChar = charset && CFCharacterSetIsLongCharacterMember(charset, codepoint);
					if (charset) {
						CFRelease(charset);
					}
					if (hasChar && CTFontGetGlyphsForCharacters(matched, chars, glyphs, baseCount) && glyphs[0] != 0) {
						CFStringRef targetPS = CTFontCopyPostScriptName(matched);
						const str psName = CopyCoreFoundationString(targetPS);
						const bool isLastResort = psName.find("LastResort") != str::npos;
						CFURLRef url = isLastResort ? nullptr : static_cast<CFURLRef>(CTFontCopyAttribute(matched, kCTFontURLAttribute));
						if (url) {
							CFStringRef fsPath = CFURLCopyFileSystemPath(url, kCFURLPOSIXPathStyle);
							if (fsPath) {
								const str path = CopyCoreFoundationString(fsPath);
								CFRelease(fsPath);
								if (!path.empty() && path.find("LastResort") == str::npos) {
									// match face index inside .ttc collections by PostScript name
									u32 faceIndex = 0;
									if (targetPS) {
										CFArrayRef collection = CTFontManagerCreateFontDescriptorsFromURL(url);
										if (collection) {
											const CFIndex count = CFArrayGetCount(collection);
											for (CFIndex i = 0; i < count; ++i) {
												auto desc = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(collection, i));
												auto ps = static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(desc, kCTFontNameAttribute));
												if (ps) {
													const bool same = CFStringCompare(ps, targetPS, 0) == kCFCompareEqualTo;
													CFRelease(ps);
													if (same) {
														faceIndex = static_cast<u32>(i);
														break;
													}
												}
											}
											CFRelease(collection);
										}
									}
									found = FaceOf(path, faceIndex);
								}
							}
							CFRelease(url);
						}
						if (targetPS) {
							CFRelease(targetPS);
						}
					}
					CFRelease(matched);
				}
			}
			CFRelease(sample);
			return found;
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
			_impl = New<Impl>(MemTag::UI);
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
