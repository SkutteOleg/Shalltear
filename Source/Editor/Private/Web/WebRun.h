#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear::WebRun {

	inline constexpr std::string_view ThisComputer = "browser";
	inline constexpr std::string_view ChromePrefix = "chrome:";

	struct Options {
		str folder;
		str debugFolder;
		str browser;
		str device;
		str arguments;
	};

	SHALLTEAR_EDITOR_API str PageAddress(u16 port, std::string_view arguments = {});
	SHALLTEAR_EDITOR_API str BuildBrowserLaunchCommand(const str& browser, const str& address);

	SHALLTEAR_EDITOR_API Vector<str> MakeChromeCommands(const str& adb, std::string_view serial, u16 port, std::string_view address);

	SHALLTEAR_EDITOR_API bool Start(const Options& options, str& outError);
	SHALLTEAR_EDITOR_API bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError);
	SHALLTEAR_EDITOR_API bool IsRunning();
	SHALLTEAR_EDITOR_API u16 GetPort();
	SHALLTEAR_EDITOR_API void Stop();
	SHALLTEAR_EDITOR_API int RunToEnd(const Options& options, u32 startSeconds);
	SHALLTEAR_EDITOR_API void PumpEditor();
	SHALLTEAR_EDITOR_API void Shutdown();

	SHALLTEAR_EDITOR_API const IBuildDeviceRunner& GetDeviceRunner();

} // namespace Shalltear::WebRun
