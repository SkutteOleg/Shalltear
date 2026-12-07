#include "Platform/NativeFile.h"
#include "Platform/Posix/PosixFile.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>

#include <sys/stat.h>

extern "C" {
int ShalltearHostOpenContent(const char* path, char* address, int capacity, double* size);
int ShalltearHostReadContent(const char* address, double offset, Shalltear::u8* out, int size);
}

namespace Shalltear::Platform {

	namespace {

		constexpr size_t CONTENT_READ_PART = 64u << 20;

		// file system descriptor, or a content entry (Blob's object address)
		struct WebFile {
			int descriptor = -1;
			str address;
			u64 size = 0;
		};

		WebFile* OfDescriptor(int descriptor) {
			if (descriptor < 0) {
				return nullptr;
			}
			WebFile* file = New<WebFile>(MemTag::Platform);
			file->descriptor = descriptor;
			return file;
		}

		bool ReadContentAt(const WebFile& file, u64 offset, std::span<u8> out) {
			if (offset > file.size || out.size() > file.size - offset) {
				return false;
			}
			for (size_t done = 0; done < out.size();) {
				const size_t part = std::min(out.size() - done, CONTENT_READ_PART);
				if (ShalltearHostReadContent(file.address.c_str(), static_cast<double>(offset + done), out.data() + done,
											 static_cast<int>(part)) == 0) {
					return false;
				}
				done += part;
			}
			return true;
		}

	} // anonymous namespace

	void* OpenFileForRead(const str& utf8Path, FileSharing) {
		return OfDescriptor(Posix::OpenDescriptorForRead(utf8Path.c_str()));
	}

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		const str path(relativePath);
		double size = 0.0;
		str address(256, '\0');
		int length = ShalltearHostOpenContent(path.c_str(), address.data(), static_cast<int>(address.size()), &size);
		if (length >= static_cast<int>(address.size())) {
			address.assign(static_cast<size_t>(length) + 1, '\0');
			length = ShalltearHostOpenContent(path.c_str(), address.data(), static_cast<int>(address.size()), &size);
		}
		if (length <= 0 || length >= static_cast<int>(address.size()) || size < 0.0) {
			return nullptr;
		}
		address.resize(static_cast<size_t>(length));
		WebFile* file = New<WebFile>(MemTag::Platform);
		file->address = std::move(address);
		file->size = static_cast<u64>(size);
		outBase = 0;
		outSize = file->size;
		return file;
	}

	void* ReopenFile(void* file, FileSharing) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return nullptr;
		}
		if (!web->address.empty()) {
			return New<WebFile>(MemTag::Platform, *web);
		}
		return OfDescriptor(Posix::DuplicateDescriptor(web->descriptor));
	}

	void CloseFile(void* file) {
		if (WebFile* web = static_cast<WebFile*>(file)) {
			if (web->descriptor >= 0) {
				Posix::CloseDescriptor(web->descriptor);
			}
			Delete(web);
		}
	}

	bool CanReplaceFile(const str&) {
		return true;
	}

	bool GetFileSize(void* file, u64& outSize) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return false;
		}
		if (!web->address.empty()) {
			outSize = web->size;
			return true;
		}
		return Posix::GetDescriptorSize(web->descriptor, outSize);
	}

	bool ReadFileAt(void* file, u64 offset, std::span<u8> out) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return false;
		}
		return web->address.empty() ? Posix::ReadDescriptorAt(web->descriptor, offset, out) : ReadContentAt(*web, offset, out);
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
