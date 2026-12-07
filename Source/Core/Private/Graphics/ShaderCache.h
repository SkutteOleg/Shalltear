#pragma once

#include "Graphics/ShaderCompiler.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"
#include "Shalltear/Core/Types.h"

#include <span>
#include <string_view>

namespace Shalltear {

	class ShaderCache {
	public:
		static u64 ComputeEntryKey(
			u64 bufferHash,
			u64 assetHash,
			std::string_view assetDirectory,
			std::span<const str> defines,
			ShaderStageKind stage,
			ShaderCompileMode mode,
			ShaderTarget target = ShaderTarget::Spirv);

		static bool TryLoad(u64 entryKey, Vector<u8>& outSpirv, Vector<ShaderIncludeDependency>& outIncludes);

		static void Store(u64 entryKey, std::span<const ShaderIncludeDependency> includes, std::span<const u8> spirv);

		// includes as returned by TryLoad or passed to Store
		static bool TryLoadTranslated(u64 entryKey, std::span<const ShaderIncludeDependency> includes, u64 translatorStamp,
									  Vector<u8>& outBlob);

		static void StoreTranslated(u64 entryKey, std::span<const ShaderIncludeDependency> includes, u64 translatorStamp,
									std::span<const u8> blob);

		static Path GetCacheDirectory();
	};

} // namespace Shalltear
