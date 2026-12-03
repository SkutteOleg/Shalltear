#include "Platform/NativeFile.h"
#include "Platform/Process.h"

#include "Shalltear/Core/FileSystem.h"

#include <sys/stat.h>

namespace Shalltear::Platform {

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		const str directory = Path(GetExecutablePath()).GetDirectory();
		if (directory.empty()) {
			return nullptr;
		}
		void* file = OpenFileForRead(directory + "/" + str(relativePath), FileSharing::ReadDelete);
		u64 size = 0;
		if (file && !GetFileSize(file, size)) {
			CloseFile(file);
			return nullptr;
		}
		outBase = 0;
		outSize = size;
		return file;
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
