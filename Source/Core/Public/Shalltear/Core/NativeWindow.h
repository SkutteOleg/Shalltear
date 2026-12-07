#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear {

	enum class NativeWindowSystem : u8 {
		None = 0,
		Win32,
		Xlib,
		Wayland,
		Android,
		Web,
	};

	struct NativeWindowHandle {
		NativeWindowSystem system = NativeWindowSystem::None;
		// HINSTANCE, Display*, wl_display*, null, null
		void* display = nullptr;
		// HWND, Window (an XID), wl_surface*, ANativeWindow*, canvas selector (const char*)
		void* window = nullptr;
	};

} // namespace Shalltear
