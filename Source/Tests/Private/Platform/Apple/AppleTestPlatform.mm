#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/Apple/AppleTestPlatform.h"
#include "Platform/TextInputBackend.h"

#import <CoreFoundation/CoreFoundation.h>
#import <CoreText/CoreText.h>

#include <TargetConditionals.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <poll.h>
#include <signal.h>
#include <sys/event.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

#if !TARGET_OS_IPHONE
		std::vector<str> SplitCommandLine(const str& commandLine) {
			std::vector<str> arguments;
			str current;
			bool quoted = false;
			bool any = false;
			for (char c : commandLine) {
				if (c == '"') {
					quoted = !quoted;
					any = true;
				} else if ((c == ' ' || c == '\t') && !quoted) {
					if (any) {
						arguments.push_back(current);
						current.clear();
						any = false;
					}
				} else {
					current += c;
					any = true;
				}
			}
			if (any) {
				arguments.push_back(current);
			}
			return arguments;
		}
#endif

		struct OpenedLibrary {
			void* base = nullptr;
			void* handle = nullptr;
		};
		std::vector<OpenedLibrary> _opened;

		bool Names(std::string_view file, std::string_view wanted) {
			if (file.starts_with("lib") && !wanted.starts_with("lib")) {
				file.remove_prefix(3);
			}
			return file == wanted || (file.starts_with(wanted) && file.substr(wanted.size()).starts_with("."));
		}

		str CopyCoreFoundationString(CFStringRef value) {
			if (!value) {
				return {};
			}
			const CFIndex length = CFStringGetLength(value);
			const CFIndex maxBytes = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
			str out(static_cast<size_t>(maxBytes), '\0');
			if (!CFStringGetCString(value, out.data(), maxBytes, kCFStringEncodingUTF8)) {
				return {};
			}
			out.resize(std::strlen(out.c_str()));
			return out;
		}

	} // anonymous namespace

	namespace Apple {

		const char* SystemLibraryName() {
			return "/usr/lib/system/libsystem_kernel.dylib";
		}

		void SleepMs(u32 milliseconds) {
			timespec duration{static_cast<time_t>(milliseconds / 1000), static_cast<long>(milliseconds % 1000) * 1000000L};
			::nanosleep(&duration, nullptr);
		}

		pid_t Spawn(const str& commandLine) {
#if TARGET_OS_IPHONE
			(void)commandLine;
			return -1;
#else
			std::vector<str> arguments = SplitCommandLine(commandLine);
			if (arguments.empty()) {
				return -1;
			}
			const pid_t child = ::fork();
			if (child != 0) {
				return child;
			}
			std::vector<char*> argv;
			for (str& argument : arguments) {
				argv.push_back(argument.data());
			}
			argv.push_back(nullptr);
			::execvp(argv[0], argv.data());
			::_exit(127);
#endif
		}

		bool WaitPid(pid_t child, u32 timeoutMs, i32& outExitCode) {
			for (u32 waited = 0;; waited += 10) {
				int status = 0;
				const pid_t reaped = ::waitpid(child, &status, WNOHANG);
				if (reaped == child) {
					outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
					return true;
				}
				if (reaped < 0 || waited >= timeoutMs) {
					return false;
				}
				SleepMs(10);
			}
		}

		void RememberOpened(void* base, void* handle) {
			_opened.push_back({base, handle});
		}

		str FindNeededOutside(const str& file, std::span<const std::string_view> allowedPrefixes) {
			std::ifstream stream(file, std::ios::binary);
			const std::vector<char> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
			if (bytes.size() < sizeof(mach_header_64)) {
				return "<unreadable>";
			}
			const auto* header = reinterpret_cast<const mach_header_64*>(bytes.data());
			if (header->magic != MH_MAGIC_64) {
				return "<not Mach-O 64>";
			}
			size_t cursor = sizeof(mach_header_64);
			const size_t end = cursor + header->sizeofcmds;
			if (end > bytes.size()) {
				return "<truncated load commands>";
			}
			for (u32 i = 0; i < header->ncmds; ++i) {
				const auto* cmd = reinterpret_cast<const load_command*>(bytes.data() + cursor);
				if (cmd->cmdsize < sizeof(load_command) || cursor + cmd->cmdsize > end) {
					return "<corrupt load command>";
				}
				if (cmd->cmd == LC_LOAD_DYLIB || cmd->cmd == LC_LOAD_WEAK_DYLIB || cmd->cmd == LC_REEXPORT_DYLIB) {
					const auto* dylib = reinterpret_cast<const dylib_command*>(cmd);
					if (dylib->dylib.name.offset < cmd->cmdsize) {
						const char* namePtr = bytes.data() + cursor + dylib->dylib.name.offset;
						const size_t maxLen = cmd->cmdsize - dylib->dylib.name.offset;
						const std::string_view needed(namePtr, ::strnlen(namePtr, maxLen));
						bool allowed = false;
						for (std::string_view prefix : allowedPrefixes) {
							if (needed.starts_with(prefix)) {
								allowed = true;
								break;
							}
						}
						if (!allowed) {
							return str(needed);
						}
					}
				}
				cursor += cmd->cmdsize;
			}
			return {};
		}

	} // namespace Apple

	struct HeldFile {
		int descriptor = -1;
	};

	struct OutputPipe {
		int read = -1;
		int write = -1;
	};

	str GetEnvironment(const char* name) {
		const char* value = std::getenv(name);
		return value ? str(value) : str();
	}

	void SetEnvironment(const char* name, const str& value) {
		if (value.empty()) {
			::unsetenv(name);
		} else {
			::setenv(name, value.c_str(), 1);
		}
	}

	char GetSearchPathSeparator() {
		return ':';
	}

	bool ToolDirectoriesFollowEnvironment() {
		return false;
	}

	str GetAbsoluteRoot() {
		return "/";
	}

	size_t GetPageSize() {
		return static_cast<size_t>(::sysconf(_SC_PAGESIZE));
	}

	u8* AllocateGuarded(size_t committedBytes) {
		const size_t page = GetPageSize();
		const size_t committedAligned = (committedBytes + page - 1) & ~(page - 1);
		void* base = ::mmap(nullptr, committedAligned + page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (base == MAP_FAILED) {
			return nullptr;
		}
		::mprotect(base, committedAligned, PROT_READ | PROT_WRITE);
		return static_cast<u8*>(base) + (committedAligned - committedBytes);
	}

	void FreeGuarded(u8* base, size_t committedBytes) {
		if (!base) {
			return;
		}
		const size_t page = GetPageSize();
		const size_t committedAligned = (committedBytes + page - 1) & ~(page - 1);
		u8* region = base - (committedAligned - committedBytes);
		::munmap(region, committedAligned + page);
	}

	void* AllocateAligned(size_t size, size_t alignment) {
		void* block = nullptr;
		const size_t accepted = alignment < sizeof(void*) ? sizeof(void*) : alignment;
		return ::posix_memalign(&block, accepted, size) == 0 ? block : nullptr;
	}

	void FreeAligned(void* block) {
		std::free(block);
	}

	void* ImageOf(const void* address) {
		if (!address) {
			return nullptr;
		}
		Dl_info info{};
		return ::dladdr(address, &info) != 0 ? info.dli_fbase : nullptr;
	}

	void* FindLoadedLibrary(std::string_view fileName) {
		const u32 count = ::_dyld_image_count();
		for (u32 i = 0; i < count; ++i) {
			const char* rawPath = ::_dyld_get_image_name(i);
			if (!rawPath) {
				continue;
			}
			const std::string_view path(rawPath);
			if (path == fileName) {
				return const_cast<mach_header*>(::_dyld_get_image_header(i));
			}
			const size_t slash = path.rfind('/');
			const std::string_view base = slash == std::string_view::npos ? path : path.substr(slash + 1);
			if (Names(base, fileName)) {
				return const_cast<mach_header*>(::_dyld_get_image_header(i));
			}
		}
		return nullptr;
	}

	void* GetSystemImage() {
		return FindLoadedLibrary(Apple::SystemLibraryName());
	}

	void* OpenLibrary(const str& path) {
		const str resolved = path.find('/') == str::npos ? "./" + path : path;
		void* handle = ::dlopen(resolved.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!handle) {
			return nullptr;
		}
		void* base = nullptr;
		const u32 count = ::_dyld_image_count();
		for (u32 i = count; i > 0; --i) {
			const u32 index = i - 1;
			const char* imageName = ::_dyld_get_image_name(index);
			if (!imageName || !*imageName) {
				continue;
			}
			void* probe = ::dlopen(imageName, RTLD_NOLOAD | RTLD_LOCAL);
			if (probe) {
				const bool same = (reinterpret_cast<uintptr_t>(probe) & ~uintptr_t(3)) ==
								  (reinterpret_cast<uintptr_t>(handle) & ~uintptr_t(3));
				::dlclose(probe);
				if (same) {
					base = const_cast<mach_header*>(::_dyld_get_image_header(index));
					break;
				}
			}
		}
		if (!base) {
			::dlclose(handle);
			return nullptr;
		}
		Apple::RememberOpened(base, handle);
		return base;
	}

	void CloseLibrary(void* library) {
		for (size_t index = 0; index < _opened.size(); ++index) {
			if (_opened[index].base == library) {
				::dlclose(_opened[index].handle);
				_opened.erase(_opened.begin() + static_cast<ptrdiff_t>(index));
				return;
			}
		}
	}

	void* FindSymbol(void* library, const char* name) {
		for (const OpenedLibrary& opened : _opened) {
			if (opened.base == library) {
				return ::dlsym(opened.handle, name);
			}
		}
		return nullptr;
	}

	bool ChangesDisplayModes() {
#if TARGET_OS_IPHONE
		return false;
#else
		return true;
#endif
	}

	bool FileNamesFoldCase() {
		return true;
	}

	const char* GetCommonImportName() {
#ifdef SHALLTEAR_SHARED
		return "ShalltearCore";
#else
		return "";
#endif
	}

	str MakeCompilerAlias(const str& compilerPath, const str& directory) {
		const str alias = directory + "/alias-clang++";
		::unlink(alias.c_str());
		return ::symlink(compilerPath.c_str(), alias.c_str()) == 0 ? alias : str();
	}

	bool StaticModulesShareTypeInfo() {
		return false;
	}

	bool OptimizesDebugBuilds() {
		return true;
	}

	bool HasGuardPages() {
		return true;
	}

	bool FlushesDenormals() {
		return true;
	}

	bool LoadsModules() {
#if TARGET_OS_IPHONE
		return false;
#else
		return true;
#endif
	}

	bool WatchesDirectories() {
#if TARGET_OS_IPHONE
		return false;
#else
		return true;
#endif
	}

	const Shalltear::TextInputBackend* DefaultTextInputBackend() {
#if TARGET_OS_IPHONE
		static const Shalltear::TextInputBackend unshared{};
		return &unshared;
#else
		return nullptr;
#endif
	}

	bool HasSockets() {
		return true;
	}

	str PageOrigin() {
		return {};
	}

	bool DenyDirectoryWrites(const str& directory) {
		std::error_code ec;
		const std::filesystem::path root(directory);
		std::filesystem::permissions(root, std::filesystem::perms::owner_write | std::filesystem::perms::group_write | std::filesystem::perms::others_write,
									 std::filesystem::perm_options::remove, ec);
		if (ec) {
			return false;
		}
		for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
			std::error_code itemEc;
			std::filesystem::permissions(entry.path(),
										 std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
											 std::filesystem::perms::others_write,
										 std::filesystem::perm_options::remove, itemEc);
		}
		return true;
	}

	void AllowDirectoryWrites(const str& directory) {
		std::error_code ec;
		const std::filesystem::path root(directory);
		std::filesystem::permissions(root, std::filesystem::perms::owner_write, std::filesystem::perm_options::add, ec);
		for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
			std::error_code itemEc;
			std::filesystem::permissions(entry.path(), std::filesystem::perms::owner_write, std::filesystem::perm_options::add, itemEc);
		}
	}

	bool DenyFileReads(const str& file) {
		std::error_code ec;
		std::filesystem::permissions(std::filesystem::path(file),
									 std::filesystem::perms::owner_read | std::filesystem::perms::group_read |
										 std::filesystem::perms::others_read,
									 std::filesystem::perm_options::remove, ec);
		return !ec;
	}

	void AllowFileReads(const str& file) {
		std::error_code ec;
		std::filesystem::permissions(std::filesystem::path(file), std::filesystem::perms::owner_read, std::filesystem::perm_options::add,
									 ec);
	}

	bool OpenFileRefusesDelete() {
		return false;
	}

	bool OpenFileRefusesWriter() {
		return true;
	}

	HeldFile* HoldFile(const str& path) {
		const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
		if (descriptor < 0) {
			return nullptr;
		}
		if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
			::close(descriptor);
			return nullptr;
		}
		HeldFile* held = new HeldFile;
		held->descriptor = descriptor;
		return held;
	}

	void ReleaseFile(HeldFile* file) {
		if (file) {
			::close(file->descriptor);
			delete file;
		}
	}

	OutputPipe* OpenOutputPipe() {
		int ends[2] = {-1, -1};
		if (::pipe(ends) != 0) {
			return nullptr;
		}
		::fcntl(ends[0], F_SETFD, FD_CLOEXEC);
		::fcntl(ends[1], F_SETFD, FD_CLOEXEC);
		return new OutputPipe{ends[0], ends[1]};
	}

	void CloseOutputPipeWriter(OutputPipe* pipe) {
		if (pipe && pipe->write >= 0) {
			::close(pipe->write);
			pipe->write = -1;
		}
	}

	bool OutputPipeEnds(OutputPipe* pipe, u32 timeoutMilliseconds) {
		pollfd entry{pipe->read, POLLIN, 0};
		if (::poll(&entry, 1, static_cast<int>(timeoutMilliseconds)) <= 0) {
			return false;
		}
		char byte = 0;
		return ::read(pipe->read, &byte, 1) == 0;
	}

	void CloseOutputPipe(OutputPipe* pipe) {
		if (pipe) {
			CloseOutputPipeWriter(pipe);
			::close(pipe->read);
			delete pipe;
		}
	}

	u32 GetProcessId() {
		return static_cast<u32>(::getpid());
	}

	std::vector<u32> ListProcessThreads() {
		std::vector<u32> threads;
		thread_act_array_t list = nullptr;
		mach_msg_type_number_t count = 0;
		if (::task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS) {
			return threads;
		}
		threads.reserve(count);
		for (mach_msg_type_number_t i = 0; i < count; ++i) {
			thread_identifier_info_data_t idInfo{};
			mach_msg_type_number_t infoCount = THREAD_IDENTIFIER_INFO_COUNT;
			if (::thread_info(list[i], THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&idInfo), &infoCount) == KERN_SUCCESS) {
				threads.push_back(static_cast<u32>(idInfo.thread_id));
			} else {
				threads.push_back(static_cast<u32>(list[i]));
			}
			::mach_port_deallocate(mach_task_self(), list[i]);
		}
		::vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(list), count * sizeof(thread_act_t));
		return threads;
	}

	bool ReadsThreadEntries() {
		return false;
	}

	std::vector<u32> ListImageThreads(void*) {
		return {};
	}

	bool IsArtifactKind(const str& file, bool, str& outWhy) {
		std::ifstream stream(file, std::ios::binary);
		mach_header_64 header{};
		stream.read(reinterpret_cast<char*>(&header), sizeof(header));
		if (stream.gcount() != sizeof(header) || header.magic != MH_MAGIC_64) {
			outWhy = "not a 64-bit Mach-O binary";
			return false;
		}
		outWhy = "Mach-O filetype " + std::to_string(header.filetype) + " cputype " + std::to_string(header.cputype);
		return header.cputype == CPU_TYPE_ARM64 && (header.filetype == MH_EXECUTE || header.filetype == MH_DYLIB);
	}

	bool ReadsTextAsUTF8(const str&, str& outWhy) {
		outWhy.clear();
		return true;
	}

	void BlankUnloadedSections(str& binary) {
		if (binary.size() < sizeof(mach_header_64)) {
			return;
		}
		const auto* header = reinterpret_cast<const mach_header_64*>(binary.data());
		if (header->magic != MH_MAGIC_64) {
			return;
		}
		size_t cursor = sizeof(mach_header_64);
		const size_t end = cursor + header->sizeofcmds;
		if (end > binary.size()) {
			return;
		}
		for (u32 i = 0; i < header->ncmds; ++i) {
			const auto* cmd = reinterpret_cast<const load_command*>(binary.data() + cursor);
			if (cmd->cmdsize < sizeof(load_command) || cursor + cmd->cmdsize > end) {
				return;
			}
			if (cmd->cmd == LC_SEGMENT_64) {
				const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
				if (std::strcmp(seg->segname, "__DWARF") == 0 && seg->fileoff + seg->filesize <= binary.size()) {
					std::memset(binary.data() + seg->fileoff, 0, static_cast<size_t>(seg->filesize));
				}
			} else if (cmd->cmd == LC_SYMTAB && cmd->cmdsize >= sizeof(symtab_command)) {
				const auto* symtab = reinterpret_cast<const symtab_command*>(cmd);
				const size_t symsEnd = static_cast<size_t>(symtab->symoff) + static_cast<size_t>(symtab->nsyms) * sizeof(nlist_64);
				const size_t strsEnd = static_cast<size_t>(symtab->stroff) + static_cast<size_t>(symtab->strsize);
				if (symsEnd <= binary.size() && strsEnd <= binary.size()) {
					const auto* syms = reinterpret_cast<const nlist_64*>(binary.data() + symtab->symoff);
					for (u32 s = 0; s < symtab->nsyms; ++s) {
						if ((syms[s].n_type & N_STAB) == 0) {
							continue;
						}
						const u32 strx = syms[s].n_un.n_strx;
						if (strx == 0 || strx >= symtab->strsize) {
							continue;
						}
						char* text = binary.data() + symtab->stroff + strx;
						const size_t maxLen = static_cast<size_t>(symtab->strsize - strx);
						const size_t len = ::strnlen(text, maxLen);
						std::memset(text, 0, len);
					}
				}
			}
			cursor += cmd->cmdsize;
		}
	}

	bool MonitorsAlwaysReportRefreshRate() {
		return false;
	}

	str FindSystemFont(std::string_view fileName) {
		const char* dirs[] = {"/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts"};
		for (const char* dir : dirs) {
			std::error_code ec;
			if (!std::filesystem::is_directory(dir, ec)) {
				continue;
			}
			for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
				if (!entry.is_regular_file(ec)) {
					continue;
				}
				const str name = entry.path().filename().string();
				if (name.size() == fileName.size() && ::strncasecmp(name.c_str(), fileName.data(), fileName.size()) == 0) {
					return entry.path().generic_string();
				}
			}
		}
		return {};
	}

	bool SystemFontsCover(char32_t codepoint) {
		UniChar chars[2];
		CFIndex charCount = 0;
		if (codepoint <= 0xFFFFu) {
			chars[0] = static_cast<UniChar>(codepoint);
			charCount = 1;
		} else if (codepoint <= 0x10FFFFu) {
			const u32 shifted = codepoint - 0x10000u;
			chars[0] = static_cast<UniChar>(0xD800u + (shifted >> 10));
			chars[1] = static_cast<UniChar>(0xDC00u + (shifted & 0x3FFu));
			charCount = 2;
		} else {
			return false;
		}
		CFStringRef sample = CFStringCreateWithCharacters(kCFAllocatorDefault, chars, charCount);
		if (!sample) {
			return false;
		}
		CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 16.0, nullptr);
		bool covered = false;
		if (base) {
			CTFontRef matched = CTFontCreateForString(base, sample, CFRangeMake(0, charCount));
			CFRelease(base);
			if (matched) {
				CGGlyph glyphs[2] = {};
				CFCharacterSetRef charset = CTFontCopyCharacterSet(matched);
				const bool hasChar = charset && CFCharacterSetIsLongCharacterMember(charset, codepoint);
				if (charset) {
					CFRelease(charset);
				}
				if (hasChar && CTFontGetGlyphsForCharacters(matched, chars, glyphs, charCount) && glyphs[0] != 0) {
					CFURLRef url = static_cast<CFURLRef>(CTFontCopyAttribute(matched, kCTFontURLAttribute));
					if (url) {
						CFStringRef path = CFURLCopyFileSystemPath(url, kCFURLPOSIXPathStyle);
						if (path) {
							const str utf8 = CopyCoreFoundationString(path);
							covered = !utf8.empty() && utf8.find("LastResort") == str::npos;
							CFRelease(path);
						}
						CFRelease(url);
					}
				}
				CFRelease(matched);
			}
		}
		CFRelease(sample);
		return covered;
	}

	ProcessResult RunProcess(const str& commandLine, u32 timeoutMs) {
		ProcessResult result;
		const pid_t child = Apple::Spawn(commandLine);
		if (child < 0) {
			return result;
		}
		result.started = true;
		result.exited = Apple::WaitPid(child, timeoutMs, result.exitCode);
		if (!result.exited) {
			::kill(child, SIGKILL);
			int status = 0;
			::waitpid(child, &status, 0);
		}
		return result;
	}

	str RunCommand(const str& commandLine, int& outExitCode) {
#if TARGET_OS_IPHONE
		(void)commandLine;
		outExitCode = -1;
		return {};
#else
		const str command = commandLine + " 2>&1";
		str output;
		FILE* pipe = ::popen(command.c_str(), "r");
		if (!pipe) {
			outExitCode = -1;
			return output;
		}
		char buffer[512];
		while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
			output += buffer;
		}
		const int status = ::pclose(pipe);
		outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		return output;
#endif
	}

	bool RunHelperProcess(int, char**, int&) {
		return false;
	}

	str GetEnvironmentProbeCommand(const char* name, const str& receiptPath, str& outUnsetText) {
		outUnsetText = "[]";
		return "sh -c \"echo [$" + str(name) + "] > '" + receiptPath + "'\"";
	}

	str GetEditorProbeCommand(const str& receiptPath) {
		return "sh -c \"echo '[{file}] [{line}]' > '" + receiptPath + "'\"";
	}

	bool ExecutablesCarryIcons() {
		return false;
	}

	std::vector<IconImage> ReadExecutableIcon(const str&) {
		return {};
	}

	void SleepFor(f64 seconds) {
		if (seconds <= 0.0) {
			return;
		}
		constexpr f64 MAX_SLEEP_SECONDS = 1.0e7;
		constexpr i64 NS_PER_SECOND = 1000000000ll;
		const i64 totalNs = static_cast<i64>(std::min(seconds, MAX_SLEEP_SECONDS) * 1.0e9);
		if (totalNs <= 0) {
			return;
		}
		timespec start{};
		::clock_gettime(CLOCK_MONOTONIC, &start);
		const i64 deadlineNs = static_cast<i64>(start.tv_sec) * NS_PER_SECOND + static_cast<i64>(start.tv_nsec) + totalNs;
		const int kq = ::kqueue();
		if (kq >= 0) {
			for (;;) {
				timespec now{};
				::clock_gettime(CLOCK_MONOTONIC, &now);
				const i64 remainNs = deadlineNs - (static_cast<i64>(now.tv_sec) * NS_PER_SECOND + static_cast<i64>(now.tv_nsec));
				if (remainNs <= 0) {
					break;
				}
				struct kevent64_s timer{};
				EV_SET64(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, remainNs, 0, 0, 0);
				struct kevent64_s fired{};
				const int rc = ::kevent64(kq, &timer, 1, &fired, 1, 0, nullptr);
				if (rc == -1 && errno != EINTR) {
					break;
				}
			}
			::close(kq);
			return;
		}
		timespec remaining{};
		remaining.tv_sec = static_cast<time_t>(totalNs / NS_PER_SECOND);
		remaining.tv_nsec = static_cast<long>(totalNs % NS_PER_SECOND);
		while (::nanosleep(&remaining, &remaining) == -1 && errno == EINTR) {
		}
	}

} // namespace TestPlatform
