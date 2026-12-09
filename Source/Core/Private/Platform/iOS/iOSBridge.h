#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Input/Input.h"
#include "Shalltear/Core/Input/InputCodes.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Screen.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear::iOS {

	using EntryFunction = int (*)(int, char**);

	SHALLTEAR_CORE_API int RunApplication(int argc, char** argv, EntryFunction entry);

	bool IsApplicationRunning();

	void* GetMetalLayer();
	void* GetUIWindow();
	void* GetRootViewController();

	Vec2I GetDrawableSizePx();
	f32 GetContentScale();
	f32 GetDisplayRefreshRate();

	void SetPreferredOrientation(ScreenOrientation orientation);
	ScreenOrientation GetCurrentOrientation(Vec2I fallbackSizePx);

	SHALLTEAR_CORE_API void SetUserDataDirectoryOverride(const str& directory);

	void RequestSoftKeyboard(const TextInputDesc& desc, const TextInputState& state, u64 count);
	void UpdateSoftKeyboardState(const TextInputState& state, u64 count);
	void DismissSoftKeyboard();

	void OnAppActiveChanged(bool active);
	void OnAppBackgroundChanged(bool backgrounded);
	void OnAppMemoryLow();
	void OnAppWillTerminate();
	void OnSafeAreaChanged();
	void OnViewResized();

	void OnTouchEvent(u32 touchId, TouchPhase phase, Vec2I clientPx, f32 pressure);
	void OnKeyEvent(Key key, bool down, bool repeat, KeyMod mods);
	void OnTextCodepoint(char32_t codepoint);

	SHALLTEAR_CORE_API Key KeyFromUsageCode(i64 usage);

} // namespace Shalltear::iOS
