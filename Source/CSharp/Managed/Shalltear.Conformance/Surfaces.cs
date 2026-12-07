using Shalltear.Interop;

namespace Shalltear.Conformance;

static class SurfaceTests {
	[ConformanceTest]
	internal static void SurfaceEventReachesSubscribers() {
		int heard = 0;
		bool available = false;
		ulong subscription = WindowEvents.SubscribeSurfaceChanged(surface => {
			heard++;
			available = surface.Available;
		});
		using WindowSurfaceEvent payload = new();
		payload.Available = true;
		WindowEvents.PublishSurfaceChanged(payload);
		EngineEvents.Unsubscribe(subscription);
		Check.Equal(1, heard);
		Check.True(available, "available crossed");
	}

	[ConformanceTest]
	internal static void AndroidIsAWindowSystem() {
		Check.Equal((byte)4, (byte)NativeWindowSystem.Android);
		Check.Equal((byte)3, (byte)RHISurfaceRotation.Rotate270);
	}

	[ConformanceTest]
	internal static void WebIsAWindowSystem() {
		Check.Equal((byte)5, (byte)NativeWindowSystem.Web);
	}
}
