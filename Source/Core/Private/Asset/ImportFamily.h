#pragma once

#include "Shalltear/Core/Graphics/ShaderTarget.h"
#include "Shalltear/Core/Graphics/TextureFamily.h"

namespace Shalltear::AssetInternal {

	// target family of imports on this thread
	TextureFamily GetImportTextureFamily();

	class TextureFamilyScope {
	public:
		explicit TextureFamilyScope(TextureFamily family);
		~TextureFamilyScope();
		TextureFamilyScope(const TextureFamilyScope&) = delete;
		TextureFamilyScope& operator=(const TextureFamilyScope&) = delete;
	private:
		TextureFamily _previous;
	};

	ShaderTarget GetImportShaderTarget();

	class ShaderTargetScope {
	public:
		explicit ShaderTargetScope(ShaderTarget target);
		~ShaderTargetScope();
		ShaderTargetScope(const ShaderTargetScope&) = delete;
		ShaderTargetScope& operator=(const ShaderTargetScope&) = delete;
	private:
		ShaderTarget _previous;
	};

} // namespace Shalltear::AssetInternal
