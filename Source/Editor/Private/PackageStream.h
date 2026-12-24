#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/CookOps.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <memory>
#include <span>

namespace Shalltear::CookOps {

	class PackageStream {
	public:
		SHALLTEAR_EDITOR_API PackageStream(const PakWriteDesc& desc, const str& outputPath);
		SHALLTEAR_EDITOR_API ~PackageStream();

		PackageStream(const PackageStream&) = delete;
		PackageStream& operator=(const PackageStream&) = delete;

		// sources in ascending Guid order
		SHALLTEAR_EDITOR_API bool Add(PakAssetSource&& source, str& outError);
		SHALLTEAR_EDITOR_API bool Finish(std::span<const str> strings, str& outError, CookReport* outReport = nullptr);

		SHALLTEAR_EDITOR_API const Vector<PakAssetSource>& GetSources() const;
	private:
		struct State;
		std::unique_ptr<State> _state;
	};

	SHALLTEAR_EDITOR_API bool CookPackageToFile(const CookClosure& closure, const PakWriteDesc& desc, const str& outputPath, str& outError,
												CookReport* outReport = nullptr);

} // namespace Shalltear::CookOps
