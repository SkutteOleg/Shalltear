#include "Platform/NativeFile.h"
#include "Platform/Posix/PosixFile.h"
#include "Platform/PosixSystem/PosixFileHandle.h"

#include <cstdint>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace Shalltear::Platform {

	namespace {

		int ToDescriptor(void* file) {
			return static_cast<int>(reinterpret_cast<std::intptr_t>(file) - 1);
		}

	} // anonymous namespace

	// descriptor 0 is valid, null handle = closed
	void* FileOfDescriptor(int descriptor) {
		return descriptor < 0 ? nullptr : reinterpret_cast<void*>(static_cast<std::intptr_t>(descriptor) + 1);
	}

	void* OpenFileForRead(const str& utf8Path, FileSharing) {
		const int descriptor = Posix::OpenDescriptorForRead(utf8Path.c_str());
		if (descriptor >= 0) {
			// no share modes here, lock probed by CanReplaceFile
			::flock(descriptor, LOCK_SH | LOCK_NB);
		}
		return FileOfDescriptor(descriptor);
	}

	bool CanReplaceFile(const str& utf8Path) {
		const int descriptor = Posix::OpenDescriptorForRead(utf8Path.c_str());
		if (descriptor < 0) {
			return true;
		}
		const bool unheld = ::flock(descriptor, LOCK_EX | LOCK_NB) == 0;
		Posix::CloseDescriptor(descriptor);
		return unheld;
	}

	void* ReopenFile(void* file, FileSharing) {
		if (!file) {
			return nullptr;
		}
		return FileOfDescriptor(Posix::DuplicateDescriptor(ToDescriptor(file)));
	}

	void CloseFile(void* file) {
		if (file) {
			Posix::CloseDescriptor(ToDescriptor(file));
		}
	}

	bool GetFileSize(void* file, u64& outSize) {
		return file && Posix::GetDescriptorSize(ToDescriptor(file), outSize);
	}

	bool ReadFileAt(void* file, u64 offset, std::span<u8> out) {
		return Posix::ReadDescriptorAt(ToDescriptor(file), offset, out);
	}

} // namespace Shalltear::Platform
