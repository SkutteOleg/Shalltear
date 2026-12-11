#include "Platform/MacOS/MacOSEditorPlatform.h"
#include "Platform/PosixDesktop/PosixSpawn.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include <mach-o/fat.h>
#include <mach-o/loader.h>

namespace Shalltear::EditorPlatform {

	namespace {

		str EnvironmentValue(const char* name) {
			const char* value = std::getenv(name);
			return value ? str(value) : str();
		}

		struct ImageFile {
			std::ifstream stream;
			u64 size = 0;

			explicit ImageFile(const Path& path) : stream(std::filesystem::path(path.CStr()), std::ios::binary) {
				if (stream && stream.seekg(0, std::ios::end)) {
					const std::streamoff end = stream.tellg();
					size = end > 0 ? static_cast<u64>(end) : 0;
				}
			}

			bool Read(u64 offset, void* out, size_t count) {
				if (offset > size || count > size - offset) {
					return false;
				}
				stream.clear();
				stream.seekg(static_cast<std::streamoff>(offset));
				stream.read(static_cast<char*>(out), static_cast<std::streamsize>(count));
				return static_cast<size_t>(stream.gcount()) == count;
			}

			template <typename T>
			bool Read(u64 offset, T& out) {
				return Read(offset, &out, sizeof(T));
			}
		};

		u32 Swap32(u32 v) {
			return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
		}

		bool ReadMachOImports(ImageFile& file, u64 baseOffset, Vector<str>& out) {
			mach_header_64 header{};
			if (!file.Read(baseOffset, header) || header.magic != MH_MAGIC_64) {
				return false;
			}
			u64 cursor = baseOffset + sizeof(mach_header_64);
			const u64 commandsEnd = cursor + header.sizeofcmds;
			if (commandsEnd > file.size) {
				return false;
			}
			for (u32 i = 0; i < header.ncmds; ++i) {
				load_command cmd{};
				if (!file.Read(cursor, cmd) || cmd.cmdsize < sizeof(load_command) || cursor + cmd.cmdsize > commandsEnd) {
					return false;
				}
				if (cmd.cmd == LC_LOAD_DYLIB || cmd.cmd == LC_LOAD_WEAK_DYLIB || cmd.cmd == LC_REEXPORT_DYLIB ||
					cmd.cmd == LC_LOAD_UPWARD_DYLIB) {
					dylib_command dylib{};
					if (cmd.cmdsize < sizeof(dylib_command) || !file.Read(cursor, dylib)) {
						return false;
					}
					const u32 nameOffset = dylib.dylib.name.offset;
					if (nameOffset >= cmd.cmdsize) {
						return false;
					}
					const size_t maxLen = cmd.cmdsize - nameOffset;
					std::vector<char> nameBuf(maxLen, '\0');
					if (!file.Read(cursor + nameOffset, nameBuf.data(), maxLen)) {
						return false;
					}
					const size_t len = ::strnlen(nameBuf.data(), maxLen);
					if (len > 0) {
						std::string_view fullName(nameBuf.data(), len);
						const size_t slash = fullName.rfind('/');
						out.emplace_back(slash == std::string_view::npos ? fullName : fullName.substr(slash + 1));
					}
				}
				cursor += cmd.cmdsize;
			}
			return true;
		}

	} // anonymous namespace

	bool OpenWithDefaultApplication(const str& path) {
		@autoreleasepool {
			NSString* text = [[NSString alloc] initWithBytes:path.data() length:path.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			const bool isWebURL = path.starts_with("http://") || path.starts_with("https://") || path.starts_with("file://");
			NSURL* url = isWebURL ? [NSURL URLWithString:text] : [NSURL fileURLWithPath:text];
			return url && [[NSWorkspace sharedWorkspace] openURL:url] == YES;
		}
	}

	bool ShouldSelectInFinder(const str& path, bool isDirectory) {
		if (!isDirectory) {
			return true;
		}
		@autoreleasepool {
			NSString* text = [[NSString alloc] initWithBytes:path.data() length:path.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			return [[NSWorkspace sharedWorkspace] isFilePackageAtPath:text] == YES;
		}
	}

	bool RevealInFileManager(const str& path, bool isDirectory) {
		@autoreleasepool {
			NSString* text = [[NSString alloc] initWithBytes:path.data() length:path.size() encoding:NSUTF8StringEncoding];
			if (!text) {
				return false;
			}
			const bool selectInParent = ShouldSelectInFinder(path, isDirectory);
			NSURL* url = [NSURL fileURLWithPath:text isDirectory:selectInParent ? NO : YES];
			if (!url) {
				return false;
			}
			if (!selectInParent) {
				return [[NSWorkspace sharedWorkspace] openURL:url] == YES;
			}
			[[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ url ]];
			return true;
		}
	}

	std::string_view GetRevealInFileManagerLabel() {
		return "Reveal in Finder";
	}

	std::string_view GetHostPlatformName() {
		return "MacOS";
	}

	bool FileNamesFoldCase() {
		return true;
	}

	std::string_view GetSharedLibrarySuffix() {
		return ".dylib";
	}

	void AppendDefaultToolDirectories(Vector<str>& out) {
		out.push_back("/opt/homebrew/bin");
		out.push_back("/usr/local/bin");
		out.push_back("/usr/bin");
	}

	void AppendExternalEditorCandidates(Vector<ExternalEditorCandidate>& out) {
		constexpr const char* CODE_FOLDER = "\"{folder}\"";
		constexpr const char* CODE_FILE = "\"{folder}\" --goto \"{file}:{line}:{column}\"";
		constexpr const char* IDE_FOLDER = "\"{folder}\"";
		constexpr const char* IDE_FILE = "--line {line} \"{file}\"";

		out.push_back({"VS Code", "/Applications/Visual Studio Code.app/Contents/Resources/app/bin/code", CODE_FOLDER, CODE_FILE});
		out.push_back({"CLion", "/Applications/CLion.app/Contents/MacOS/clion", IDE_FOLDER, IDE_FILE});
		out.push_back({"Rider", "/Applications/Rider.app/Contents/MacOS/rider", IDE_FOLDER, IDE_FILE});

		Vector<str> directories{GetMemoryResource(MemTag::Editor)};
		directories.push_back("/opt/homebrew/bin");
		directories.push_back("/usr/local/bin");
		const str home = EnvironmentValue("HOME");
		if (!home.empty()) {
			directories.push_back(home + "/.local/bin");
			directories.push_back(home + "/Applications/Visual Studio Code.app/Contents/Resources/app/bin");
			directories.push_back(home + "/Library/Application Support/JetBrains/Toolbox/scripts");
		}
		for (const str& directory : directories) {
			out.push_back({"VS Code", directory + "/code", CODE_FOLDER, CODE_FILE});
		}
		for (const str& directory : directories) {
			out.push_back({"CLion", directory + "/clion", IDE_FOLDER, IDE_FILE});
			out.push_back({"Rider", directory + "/rider", IDE_FOLDER, IDE_FILE});
		}
	}

	bool ReadImportedLibraries(const Path& binary, Vector<str>& out) {
		ImageFile file(binary);
		u32 magic = 0;
		if (!file.Read(0, magic)) {
			return false;
		}
		if (magic == MH_MAGIC_64) {
			return ReadMachOImports(file, 0, out);
		}
		if (magic == FAT_CIGAM || magic == FAT_MAGIC) {
			fat_header fat{};
			if (!file.Read(0, fat)) {
				return false;
			}
			const bool swap = (magic == FAT_CIGAM);
			const u32 count = swap ? Swap32(fat.nfat_arch) : fat.nfat_arch;
			u64 fallbackOffset = 0;
			bool hasFallback = false;
			for (u32 i = 0; i < count; ++i) {
				fat_arch arch{};
				if (!file.Read(sizeof(fat_header) + static_cast<u64>(i) * sizeof(fat_arch), arch)) {
					return false;
				}
				const cpu_type_t cpuType = static_cast<cpu_type_t>(swap ? Swap32(static_cast<u32>(arch.cputype)) : static_cast<u32>(arch.cputype));
				const u64 offset = swap ? Swap32(arch.offset) : arch.offset;
				if (!hasFallback) {
					fallbackOffset = offset;
					hasFallback = true;
				}
				if (cpuType == CPU_TYPE_ARM64) {
					return ReadMachOImports(file, offset, out);
				}
			}
			return hasFallback && ReadMachOImports(file, fallbackOffset, out);
		}
		return false;
	}

} // namespace Shalltear::EditorPlatform
