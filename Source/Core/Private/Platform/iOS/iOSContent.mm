#include "Platform/NativeFile.h"
#include "Platform/Process.h"

#include "Shalltear/Core/FileSystem.h"

#import <Foundation/Foundation.h>

namespace Shalltear::Platform {

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		void* file = nullptr;
		@autoreleasepool {
			NSString* resourceRoot = [[NSBundle mainBundle] resourcePath];
			if (resourceRoot && resourceRoot.UTF8String) {
				const str candidate = str(resourceRoot.UTF8String) + "/" + str(relativePath);
				file = OpenFileForRead(candidate, FileSharing::ReadDelete);
			}
		}
		if (!file) {
			const str directory = Path(GetExecutablePath()).GetDirectory();
			if (!directory.empty()) {
				file = OpenFileForRead(directory + "/" + str(relativePath), FileSharing::ReadDelete);
			}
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
