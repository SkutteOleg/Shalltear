#pragma once

#include "Shalltear/Core/Types.h"

#include <cerrno>
#include <span>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Shalltear::Platform::Posix {

	inline int OpenDescriptorForRead(const char* path) {
		return ::open(path, O_RDONLY | O_CLOEXEC);
	}

	inline int DuplicateDescriptor(int descriptor) {
		return ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
	}

	inline void CloseDescriptor(int descriptor) {
		::close(descriptor);
	}

	inline bool GetDescriptorSize(int descriptor, u64& outSize) {
		struct stat status{};
		if (::fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) || status.st_size < 0) {
			return false;
		}
		outSize = static_cast<u64>(status.st_size);
		return true;
	}

	inline bool ReadDescriptorAt(int descriptor, u64 offset, std::span<u8> out) {
		u8* into = out.data();
		size_t left = out.size();
		u64 at = offset;
		while (left > 0) {
			const ssize_t read = ::pread(descriptor, into, left, static_cast<off_t>(at));
			if (read < 0 && errno == EINTR) {
				continue;
			}
			if (read <= 0) {
				return false;
			}
			into += read;
			left -= static_cast<size_t>(read);
			at += static_cast<u64>(read);
		}
		return true;
	}

} // namespace Shalltear::Platform::Posix
