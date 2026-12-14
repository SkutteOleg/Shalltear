#include "TerrainTools.h"

#include "Shalltear/Core/Module/ModuleAPI.h"

namespace Shalltear {

	void RegisterTerrainTools(const void* owner) {
		(void)owner;
	}

} // namespace Shalltear

SLT_IMPLEMENT_PACKAGE(TerrainTools, &Shalltear::RegisterTerrainTools)
