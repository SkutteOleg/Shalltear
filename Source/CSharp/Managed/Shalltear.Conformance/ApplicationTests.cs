using Shalltear.Interop;

namespace Shalltear.Conformance;

static class ApplicationTests {
	static ulong IdOf(Window? window) {
		return window != null ? window.Address : 0;
	}

	[ConformanceTest]
	internal static void QuitAsksThePrimaryWindowToClose() {
		ulong primary = IdOf(WindowSystem.PrimaryWindow);
		int asked = 0;
		ulong subscription = WindowEvents.SubscribeCloseRequested(requested => {
			asked += IdOf(requested.Window) == primary ? 1 : 0;
		});
		Application.Quit();
		EngineEvents.Unsubscribe(subscription);
		Check.Equal(primary == 0 ? 0 : 1, asked);
	}

	[ConformanceTest]
	internal static void NativeHandleCrossesAsPointers() {
		NativeApplicationHandle handle = Application.NativeHandle;
		Check.Equal(handle.javaVM == 0, handle.activity == 0);
		Check.Equal(handle.javaVM == 0, handle.classLoader == 0);
		Check.Equal((nint)handle.classLoader, handle.ClassLoader);
		Check.Equal((nint)handle.javaVM, handle.JavaVM);
		Check.Equal((nint)handle.activity, handle.Activity);
	}

	[ConformanceTest]
	internal static void LifecycleEventsTakeSubscriptions() {
		ulong suspending = ApplicationEvents.SubscribeSuspending(() => {});
		ulong resumed = ApplicationEvents.SubscribeResumed(() => {});
		ulong memoryLow = ApplicationEvents.SubscribeMemoryLow(() => {});
		Check.True(suspending != 0 && resumed != 0 && memoryLow != 0, "subscribed");
		Check.True(suspending != resumed && resumed != memoryLow, "distinct");
		EngineEvents.Unsubscribe(suspending);
		EngineEvents.Unsubscribe(resumed);
		EngineEvents.Unsubscribe(memoryLow);
	}
}
