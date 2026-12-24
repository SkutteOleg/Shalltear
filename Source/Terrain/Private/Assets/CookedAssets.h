#pragma once

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Pages/CookedPages.h"

#include <memory>
#include <span>

namespace Shalltear::TerrainImpl {

	struct CookedPayload {
		std::shared_ptr<const FileReader> file;
		u64 offset = 0;
		u64 size = 0;
		// hot payload, no file
		Vector<u8> bytes{GetMemoryResource(MemTag::Asset)};

		bool Read(u64 at, std::span<u8> out) const;
	};

	struct CookedTile {
		CookedTileHeader header;
		Vector<CookedPageEntry> entries{GetMemoryResource(MemTag::Asset)};
		CookedPayload payload;
	};

	struct CookedTerrain {
		PageFormats formats;
		Vector<CookedFarEntry> far{GetMemoryResource(MemTag::Asset)};
		CookedPayload payload;
	};

	// 1 reader for each package, key valid while package is mounted
	std::shared_ptr<const FileReader> ShareCookedFile(const FileReader& packageFile);

	bool TakeCookedPayload(CookReader& payload, CookedPayload& out);

	bool IsPageFormats(const PageFormats& formats);

} // namespace Shalltear::TerrainImpl
