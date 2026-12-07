#include "Shalltear/Core/Application.h"

#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

namespace Shalltear {

	void Application::Quit() {
		const Handle<Window> primary = WindowSystem::GetPrimaryWindow();
		if (primary.IsValid()) {
			WindowEvents::CloseRequested.Publish(EventBus::GetGlobal(), WindowCloseRequestedEvent{primary});
		}
	}

	NativeApplicationHandle Application::GetNativeHandle() {
		return {};
	}

} // namespace Shalltear
