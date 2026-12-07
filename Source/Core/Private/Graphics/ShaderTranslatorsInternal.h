#pragma once

#include "Shalltear/Core/Graphics/ShaderTranslators.h"

namespace Shalltear::ShaderTranslators {

	enum class TranslateResult : u8 {
		Translated = 0,
		Refused,
		Missing
	};

	TranslateResult Translate(ShaderTarget target, std::span<const u8> spirv, Vector<u8>& outBlob, str& outError);

	u64 GetStamp(ShaderTarget target);

} // namespace Shalltear::ShaderTranslators
