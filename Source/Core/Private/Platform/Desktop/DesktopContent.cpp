#include "Platform/NativeFile.h"
#include "Platform/Process.h"

#include "Shalltear/Core/FileSystem.h"

namespace Shalltear::Platform {

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		const str directory = Path(GetExecutablePath()).GetDirectory();
		if (directory.empty()) {
			return nullptr;
		}
		void* file = OpenFileForRead(directory + "/" + str(relativePath), FileSharing::ReadDelete);
		if (!file) {
			file = OpenFileForRead(directory + "/../Resources/" + str(relativePath), FileSharing::ReadDelete);
		}
		u64 size = 0;
		if (file && !GetFileSize(file, size)) {
			CloseFile(file);
			return nullptr;
		}
		outBase = 0;
		outSize = size;
		return file;
	}

} // namespace Shalltear::Platform
