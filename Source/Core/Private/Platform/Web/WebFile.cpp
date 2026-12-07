#include "Platform/NativeFile.h"
#include "Platform/Posix/PosixFile.h"

#include "Shalltear/Core/Memory.h"

#include <sys/stat.h>

namespace Shalltear::Platform {

	namespace {

		struct WebFile {
			int descriptor = -1;
		};

		WebFile* OfDescriptor(int descriptor) {
			if (descriptor < 0) {
				return nullptr;
			}
			WebFile* file = New<WebFile>(MemTag::Platform);
			file->descriptor = descriptor;
			return file;
		}

	} // anonymous namespace

	void* OpenFileForRead(const str& utf8Path, FileSharing) {
		return OfDescriptor(Posix::OpenDescriptorForRead(utf8Path.c_str()));
	}

	void* OpenContentFile(std::string_view, u64&, u64&) {
		return nullptr;
	}

	void* ReopenFile(void* file, FileSharing) {
		return file ? OfDescriptor(Posix::DuplicateDescriptor(static_cast<WebFile*>(file)->descriptor)) : nullptr;
	}

	void CloseFile(void* file) {
		if (WebFile* web = static_cast<WebFile*>(file)) {
			Posix::CloseDescriptor(web->descriptor);
			Delete(web);
		}
	}

	bool CanReplaceFile(const str&) {
		return true;
	}

	bool GetFileSize(void* file, u64& outSize) {
		return file && Posix::GetDescriptorSize(static_cast<WebFile*>(file)->descriptor, outSize);
	}

	bool ReadFileAt(void* file, u64 offset, std::span<u8> out) {
		return file && Posix::ReadDescriptorAt(static_cast<WebFile*>(file)->descriptor, offset, out);
	}

	u64 GetFileCreationTimeUnix(const str& utf8Path) {
		struct stat status{};
		if (::stat(utf8Path.c_str(), &status) != 0 || status.st_mtime <= 0) {
			return 0;
		}
		return static_cast<u64>(status.st_mtime);
	}

	DirectoryWatcher* StartDirectoryWatcher(const Path&, FileWatcher::Callback) {
		return nullptr;
	}

	void StopDirectoryWatcher(DirectoryWatcher*) {
	}

} // namespace Shalltear::Platform
