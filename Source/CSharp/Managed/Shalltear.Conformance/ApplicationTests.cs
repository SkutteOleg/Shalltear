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

static class ServiceTests {
	[ConformanceTest]
	internal static void PermissionAnswersReachSubscribers() {
		string seen = "";
		ulong answered = PermissionEvents.SubscribeAnswered(answer => seen = answer.Name + ":" + answer.Status);
		using PermissionAnsweredEvent payload = new();
		payload.Name = "android.permission.CAMERA";
		payload.Status = PermissionStatus.Denied;
		PermissionEvents.PublishAnswered(payload);
		EngineEvents.Unsubscribe(answered);
		Check.Equal("android.permission.CAMERA:Denied", seen);
		Check.Equal(PermissionStatus.Denied, Permissions.GetStatus(""));
	}

	[ConformanceTest]
	internal static void SensorsReadZeroWhileDisabled() {
		Check.Equal(0.0f, MotionSensors.Acceleration.Length);
		Check.Equal(0.0f, MotionSensors.RotationRate.Length);
		MotionSensors.SetEnabled(true);
		MotionSensors.SetEnabled(false);
		Check.Equal(0.0f, MotionSensors.Acceleration.Length);
	}

	[ConformanceTest]
	internal static void ScreenServicesAnswer() {
		RectI safe = Screen.SafeArea;
		Check.True(safe.size.x >= 0 && safe.size.y >= 0, "safe area of negative size");
		ScreenOrientation orientation = Screen.Orientation;
		Check.True(orientation <= ScreenOrientation.LandscapeRight, "orientation out of range");
		Screen.SetKeepAwake(false);
		Haptics.Cancel();
		Check.True(!Application.OpenURL(""), "an empty URL opened");
		Check.True(!Application.ShowErrorDialog("Conformance", ""), "an empty dialog opened");
	}

	[ConformanceTest]
	internal static void UnavailableReasonFollowsTheDevice() {
		bool refused = RenderSystem.IsInitialized && !RenderSystem.IsRenderingAvailable;
		Check.Equal(refused, RenderSystem.UnavailableReason.Length > 0);
	}
}
