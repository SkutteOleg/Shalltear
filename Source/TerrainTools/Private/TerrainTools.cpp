#include "TerrainTools.h"

#include "Shalltear/Core/Module/ModuleAPI.h"

#include "Encode/Encode.h"

namespace Shalltear {

	void RegisterTerrainTools(const void* owner) {
		(void)owner;
	}

	void ShutdownTerrainTools() {
		TerrainTools::ReleaseCookReaders();
	}

} // namespace Shalltear

SLT_IMPLEMENT_PACKAGE_WITH_SHUTDOWN(TerrainTools, &Shalltear::RegisterTerrainTools, &Shalltear::ShutdownTerrainTools)
