#include "Shalltear/Core/Application.h"

#include "Platform/Android/AndroidBridge.h"

namespace Shalltear {

	void Application::Quit() {
		if (const auto finish = Android::GetBridge().GetHooks().finishActivity) {
			finish();
		}
	}

	NativeApplicationHandle Application::GetNativeHandle() {
		return {Android::GetVM(), Android::GetBridge().GetActivity(), Android::GetClassLoader()};
	}

} // namespace Shalltear
