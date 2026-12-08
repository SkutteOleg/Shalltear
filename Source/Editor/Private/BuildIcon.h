#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"

namespace Shalltear::BuildIcon {

	void DescribeSetting(Vector<BuildSettingDesc>& out);

	void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out);

	BuildStepStatus Step(BuildContext& context);

	bool HasIcon(const BuildContext& context);

	bool LoadSource(BuildContext& context, u32 largest, TextureAsset& out);

	void Fit(const TextureAsset& source, u32 canvas, u32 content, Vector<u8>& outRGBA);

	SHALLTEAR_EDITOR_API bool WriteIcns(const TextureAsset& source, Vector<u8>& out);

} // namespace Shalltear::BuildIcon
