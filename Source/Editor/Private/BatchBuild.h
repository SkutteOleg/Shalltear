#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

namespace Shalltear {

	struct BatchBuildOptions {
		bool requested = false;
		bool listProfiles = false;
		bool buildAll = false;
		bool compile = false;
		bool index = false;
		bool acceptAndroidLicense = false;
		bool run = false;
		str runSerial;
		u32 frames = 0;
		str projectPath;
		str outputOverride;
		Vector<str> profiles;
	};

	SHALLTEAR_EDITOR_API BatchBuildOptions ParseBatchBuildOptions(int argc, char* argv[]);

	int RunBatchBuild(const BatchBuildOptions& options);

	const void* GetBatchModuleBase();

} // namespace Shalltear
