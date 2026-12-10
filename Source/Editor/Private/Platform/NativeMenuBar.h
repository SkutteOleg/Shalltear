#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Widgets.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <functional>

namespace Shalltear::EditorPlatform {

	struct NativeMenuBarDesc {
		str appName = "Shalltear";
		std::function<void()> onAbout;
		std::function<void()> onRequestRestart;
		std::function<void()> onRequestQuit;
		Vector<UI::Widgets::MenuBarItemDesc> menus{GetMemoryResource(MemTag::Editor)};
	};

	// installs a host-native menu bar; returns false when the platform uses in-window menus
	SHALLTEAR_EDITOR_API bool InstallNativeMenuBar(NativeMenuBarDesc desc);
	SHALLTEAR_EDITOR_API void ClearNativeMenuBar();
	SHALLTEAR_EDITOR_API KeyMod GetNativeMenuModifiers();

} // namespace Shalltear::EditorPlatform
