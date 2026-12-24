#include "TerrainEditor.h"

#include "Assets/CookHooks.h"
#include "Encode/Encode.h"

namespace Shalltear::TerrainEditor {

	void RegisterCook(const void* owner) {
		TerrainImpl::SetCookHooks(&TerrainTools::CookTilePages, &TerrainTools::CookFarPages, owner);
	}

	void ShutdownCook() {
		TerrainTools::ReleaseCookReaders();
	}

} // namespace Shalltear::TerrainEditor
