#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Input/InputInternal.h"

namespace TestPlatform {

	using namespace Shalltear;

	void PostTouch(Handle<Window> window, u32 id, TouchPhase phase, Vec2I clientPx) {
		InputEvent event;
		switch (phase) {
		case TouchPhase::Began:
			event.type = InputEventType::TouchDown;
			break;
		case TouchPhase::Ended:
			event.type = InputEventType::TouchUp;
			break;
		case TouchPhase::Canceled:
			event.type = InputEventType::TouchCancel;
			break;
		default:
			event.type = InputEventType::TouchMove;
			break;
		}
		event.window = window;
		event.mousePosPx = clientPx;
		event.touchId = id;
		event.pressure = 1.0f;
		InputInternal::PushEvent(event);
	}

	int RunTestMain(int argc, char** argv, int (*entry)(int, char**)) {
		return entry(argc, argv);
	}

} // namespace TestPlatform
