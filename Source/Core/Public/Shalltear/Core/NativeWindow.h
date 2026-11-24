#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear {

	enum class NativeWindowSystem : u8 {
		None = 0,
		Win32,
		Xlib,
		Wayland,
		Android,
		WebCanvas,
	};

	struct NativeWindowHandle {
		NativeWindowSystem system = NativeWindowSystem::None;
		// HINSTANCE, Display*, wl_display*, null
		void* display = nullptr;
		// HWND, Window (an XID), wl_surface*, ANativeWindow*
		void* window = nullptr;
	};

} // namespace Shalltear
