#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/StringHash.h"

#include <string_view>

namespace Shalltear {

	struct ApplicationSuspendingEvent {};
	struct ApplicationResumedEvent {};
	struct ApplicationMemoryLowEvent {};

	namespace ApplicationEvents {
		inline constexpr Event<ApplicationSuspendingEvent> Suspending{"Application.Suspending"_hash};
		inline constexpr Event<ApplicationResumedEvent> Resumed{"Application.Resumed"_hash};
		inline constexpr Event<ApplicationMemoryLowEvent> MemoryLow{"Application.MemoryLow"_hash};
	} // namespace ApplicationEvents

	struct NativeApplicationHandle {
		// JavaVM*, activity's jobject (global reference, valid until next PumpEvents)
		void* javaVM = nullptr;
		void* activity = nullptr;
		// app's ClassLoader jobject (global reference, valid for process lifetime)
		void* classLoader = nullptr;
	};

	namespace Application {
		SHALLTEAR_CORE_API void Quit();
		SHALLTEAR_CORE_API NativeApplicationHandle GetNativeHandle();
		SHALLTEAR_CORE_API bool OpenURL(std::string_view url);
		// blocking until closed (not on Android/Web)
		SHALLTEAR_CORE_API bool ShowErrorDialog(std::string_view title, std::string_view text);
	} // namespace Application

} // namespace Shalltear
