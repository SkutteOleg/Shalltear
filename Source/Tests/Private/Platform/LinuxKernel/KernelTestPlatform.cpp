#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Platform/LinuxKernel/KernelTestPlatform.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace TestPlatform {

	using namespace Shalltear;

	namespace {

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

		struct OpenedLibrary {
			void* base = nullptr;
			void* handle = nullptr;
		};
		std::vector<OpenedLibrary> _opened;

		struct ImageQuery {
			const void* address = nullptr;
			void* base = nullptr;
			std::string_view fileName;
			bool found = false;
		};

		bool Names(std::string_view file, std::string_view wanted) {
			if (file.starts_with("lib") && !wanted.starts_with("lib")) {
				file.remove_prefix(3);
			}
			return file == wanted || (file.starts_with(wanted) && file.substr(wanted.size()).starts_with("."));
		}

		void* BaseOf(const dl_phdr_info* info) {
			for (int index = 0; index < info->dlpi_phnum; ++index) {
				const ElfW(Phdr) & segment = info->dlpi_phdr[index];
				if (segment.p_type == PT_LOAD) {
					Dl_info resolved{};
					const void* inside = reinterpret_cast<const void*>(info->dlpi_addr + segment.p_vaddr);
					return ::dladdr(inside, &resolved) != 0 ? resolved.dli_fbase : nullptr;
				}
			}
			return nullptr;
		}

		int VisitImage(dl_phdr_info* info, size_t, void* data) {
			ImageQuery* query = static_cast<ImageQuery*>(data);
			if (!query->fileName.empty()) {
				const std::string_view path = info->dlpi_name ? info->dlpi_name : "";
				const size_t slash = path.rfind('/');
				if (Names(slash == std::string_view::npos ? path : path.substr(slash + 1), query->fileName)) {
					query->base = BaseOf(info);
					query->found = true;
					return 1;
				}
				return 0;
			}
			for (int index = 0; index < info->dlpi_phnum; ++index) {
				const ElfW(Phdr) & segment = info->dlpi_phdr[index];
				if (segment.p_type != PT_LOAD) {
					continue;
				}
				const uintptr_t begin = info->dlpi_addr + segment.p_vaddr;
				const uintptr_t at = reinterpret_cast<uintptr_t>(query->address);
				if (at >= begin && at < begin + segment.p_memsz) {
					Dl_info resolved{};
					if (::dladdr(query->address, &resolved) != 0) {
						query->base = resolved.dli_fbase;
					}
					query->found = true;
					return 1;
				}
			}
			return 0;
		}

		bool ReadHeader(const str& file, Elf64_Ehdr& outHeader) {
			std::ifstream stream(file, std::ios::binary);
			stream.read(reinterpret_cast<char*>(&outHeader), sizeof(outHeader));
			return stream.gcount() == sizeof(outHeader) && std::memcmp(outHeader.e_ident, ELFMAG, SELFMAG) == 0;
		}

	} // anonymous namespace

	namespace Kernel {

		void SleepMs(u32 milliseconds) {
			timespec duration{static_cast<time_t>(milliseconds / 1000), static_cast<long>(milliseconds % 1000) * 1000000L};
			::nanosleep(&duration, nullptr);
		}

		pid_t Spawn(const str& commandLine, bool dieWithParent) {
			std::vector<str> arguments = SplitCommandLine(commandLine);
			if (arguments.empty()) {
				return -1;
			}
			const pid_t child = ::fork();
			if (child != 0) {
				return child;
			}
			if (dieWithParent) {
				::prctl(PR_SET_PDEATHSIG, SIGKILL);
			}
			std::vector<char*> argv;
			for (str& argument : arguments) {
				argv.push_back(argument.data());
			}
			argv.push_back(nullptr);
			::execvp(argv[0], argv.data());
			::_exit(127);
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

		str FindNeededOutside(const str& file, std::span<const std::string_view> allowed) {
			std::ifstream stream(file, std::ios::binary);
			const std::vector<char> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
			if (bytes.size() < sizeof(Elf64_Ehdr)) {
				return "<unreadable>";
			}
			const Elf64_Ehdr& header = *reinterpret_cast<const Elf64_Ehdr*>(bytes.data());
			if (header.e_shoff == 0 || header.e_shoff + static_cast<size_t>(header.e_shnum) * sizeof(Elf64_Shdr) > bytes.size()) {
				return "<no sections>";
			}
			const Elf64_Shdr* sections = reinterpret_cast<const Elf64_Shdr*>(bytes.data() + header.e_shoff);
			for (u32 index = 0; index < header.e_shnum; ++index) {
				const Elf64_Shdr& section = sections[index];
				if (section.sh_type != SHT_DYNAMIC || section.sh_link >= header.e_shnum) {
					continue;
				}
				const Elf64_Shdr& strings = sections[section.sh_link];
				const Elf64_Dyn* entries = reinterpret_cast<const Elf64_Dyn*>(bytes.data() + section.sh_offset);
				for (size_t at = 0; at < section.sh_size / sizeof(Elf64_Dyn) && entries[at].d_tag != DT_NULL; ++at) {
					if (entries[at].d_tag != DT_NEEDED) {
						continue;
					}
					const std::string_view needed = bytes.data() + strings.sh_offset + entries[at].d_un.d_val;
					bool known = false;
					for (std::string_view name : allowed) {
						known = known || needed == name;
					}
					if (!known) {
						return str(needed);
					}
				}
			}
			return {};
		}

	} // namespace Kernel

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
		void* base = ::mmap(nullptr, committedBytes + GetPageSize(), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (base == MAP_FAILED) {
			return nullptr;
		}
		::mprotect(base, committedBytes, PROT_READ | PROT_WRITE);
		return static_cast<u8*>(base);
	}

	void FreeGuarded(u8* base, size_t committedBytes) {
		if (base) {
			::munmap(base, committedBytes + GetPageSize());
		}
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
		ImageQuery query;
		query.address = address;
		::dl_iterate_phdr(&VisitImage, &query);
		return query.base;
	}

	void* FindLoadedLibrary(std::string_view fileName) {
		ImageQuery query;
		query.fileName = fileName;
		::dl_iterate_phdr(&VisitImage, &query);
		return query.base;
	}

	void* GetSystemImage() {
		return FindLoadedLibrary(Kernel::SystemLibraryName());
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
		return false;
	}

	bool FileNamesFoldCase() {
		return false;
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

	bool HasGuardPages() {
		return true;
	}

	bool FlushesDenormals() {
		return true;
	}

	bool LoadsModules() {
		return true;
	}

	bool WatchesDirectories() {
		return true;
	}

	const Shalltear::TextInputBackend* DefaultTextInputBackend() {
		return nullptr;
	}

	bool HasSockets() {
		return true;
	}

	str PageOrigin() {
		return {};
	}

	bool DenyDirectoryWrites(const str& directory) {
		int exitCode = 0;
		RunCommand("chmod -R a-w \"" + directory + "\"", exitCode);
		return exitCode == 0;
	}

	void AllowDirectoryWrites(const str& directory) {
		int exitCode = 0;
		RunCommand("chmod -R u+w \"" + directory + "\"", exitCode);
	}

	bool DenyFileReads(const str& file) {
		int exitCode = 0;
		RunCommand("chmod a-r \"" + file + "\"", exitCode);
		return exitCode == 0;
	}

	void AllowFileReads(const str& file) {
		int exitCode = 0;
		RunCommand("chmod u+r \"" + file + "\"", exitCode);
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
		if (::pipe2(ends, O_CLOEXEC) != 0) {
			return nullptr;
		}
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
		DIR* tasks = ::opendir("/proc/self/task");
		if (!tasks) {
			return threads;
		}
		while (const dirent* entry = ::readdir(tasks)) {
			if (entry->d_name[0] != '.') {
				threads.push_back(static_cast<u32>(std::strtoul(entry->d_name, nullptr, 10)));
			}
		}
		::closedir(tasks);
		return threads;
	}

	bool ReadsThreadEntries() {
		return false;
	}

	std::vector<u32> ListImageThreads(void*) {
		return {};
	}

	bool IsArtifactKind(const str& file, bool, str& outWhy) {
		Elf64_Ehdr header{};
		Elf64_Ehdr own{};
		const bool isElf = ReadHeader(file, header);
		outWhy = isElf ? "ELF type " + std::to_string(header.e_type) + " machine " + std::to_string(header.e_machine) : "not an ELF file";
		return isElf && ReadHeader("/proc/self/exe", own) && header.e_ident[EI_CLASS] == ELFCLASS64 &&
			   header.e_machine == own.e_machine && (header.e_type == ET_DYN || header.e_type == ET_EXEC);
	}

	bool ReadsTextAsUTF8(const str&, str& outWhy) {
		outWhy.clear();
		return true;
	}

	void BlankUnloadedSections(str& binary) {
		if (binary.size() < sizeof(Elf64_Ehdr) || std::memcmp(binary.data(), ELFMAG, SELFMAG) != 0) {
			return;
		}
		const Elf64_Ehdr header = *reinterpret_cast<const Elf64_Ehdr*>(binary.data());
		if (header.e_shoff == 0 || header.e_shoff + static_cast<size_t>(header.e_shnum) * sizeof(Elf64_Shdr) > binary.size()) {
			return;
		}
		for (u32 index = 0; index < header.e_shnum; ++index) {
			const Elf64_Shdr section = reinterpret_cast<const Elf64_Shdr*>(binary.data() + header.e_shoff)[index];
			if ((section.sh_flags & SHF_ALLOC) != 0 || section.sh_type == SHT_NOBITS || section.sh_offset + section.sh_size > binary.size()) {
				continue;
			}
			std::memset(binary.data() + section.sh_offset, 0, section.sh_size);
		}
	}

	ProcessResult RunProcess(const str& commandLine, u32 timeoutMs) {
		ProcessResult result;
		const pid_t child = Kernel::Spawn(commandLine, true);
		if (child < 0) {
			return result;
		}
		result.started = true;
		result.exited = Kernel::WaitPid(child, timeoutMs, result.exitCode);
		if (!result.exited) {
			::kill(child, SIGKILL);
			int status = 0;
			::waitpid(child, &status, 0);
		}
		return result;
	}

	str RunCommand(const str& commandLine, int& outExitCode) {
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
		if (seconds > 0.0) {
			std::this_thread::sleep_for(std::chrono::duration<f64>(seconds));
		}
	}

} // namespace TestPlatform
