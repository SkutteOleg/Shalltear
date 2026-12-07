#pragma once

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"

namespace EngineShaders {

	inline bool Import() {
		Shalltear::Asset* lit = Shalltear::AssetDatabase::LoadAsset(Shalltear::Path("engine://Shaders/Lit.hlsl"));
		return lit && lit->GetAssetTypeId() == Shalltear::StringHash("ShaderAsset") && !static_cast<Shalltear::ShaderAsset*>(lit)->variants.empty();
	}

} // namespace EngineShaders
