#include "Platform/NativeFile.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/PosixSystem/PosixFileHandle.h"

#include "Shalltear/Core/Log.h"

#include <android/asset_manager.h>

namespace Shalltear::Platform {

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		AAssetManager* assets = static_cast<AAssetManager*>(Android::GetAssetManager());
		if (!assets) {
			return nullptr;
		}
		const str path(relativePath);
		AAsset* asset = ::AAssetManager_open(assets, path.c_str(), AASSET_MODE_RANDOM);
		if (!asset) {
			return nullptr;
		}
		off64_t start = 0;
		off64_t length = 0;
		const int descriptor = ::AAsset_openFileDescriptor64(asset, &start, &length);
		::AAsset_close(asset);
		if (descriptor < 0) {
			SLT_LOG_ERROR("FileSystem", "'{}' is compressed inside the package. Store it uncompressed.", path);
			return nullptr;
		}
		outBase = static_cast<u64>(start);
		outSize = static_cast<u64>(length);
		return FileOfDescriptor(descriptor);
	}

} // namespace Shalltear::Platform
