#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {

	class ShaderAsset;

	namespace PrebuiltShaders {

		// shaders imported from source, all files they read under a mount
		SHALLTEAR_CORE_API bool Write(std::span<const ShaderAsset* const> shaders, Vector<u8>& out, str& outError);

		SHALLTEAR_CORE_API bool Mount(const Path& file, str& outError);
		SHALLTEAR_CORE_API void Unmount();

		bool Load(u64 sourceHash, const Path& sourcePath, ShaderTarget target, ShaderAsset& out);

	} // namespace PrebuiltShaders

} // namespace Shalltear
