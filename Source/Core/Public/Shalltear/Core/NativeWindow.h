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
		Cocoa,
		UIKit,
	};

	struct NativeWindowHandle {
		NativeWindowSystem system = NativeWindowSystem::None;
		// HINSTANCE, Display*, wl_display*, null, null, NSWindow*, UIWindow*
		void* display = nullptr;
		// HWND, Window (an XID), wl_surface*, ANativeWindow*, canvas selector (const char*), CAMetalLayer*, CAMetalLayer*
		void* window = nullptr;
	};

} // namespace Shalltear
