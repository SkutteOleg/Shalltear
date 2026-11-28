using System;
using System.Diagnostics;
using System.Globalization;

using Shalltear;

// device readout (an HTTPS answer/GPU/frame time/battery)
public sealed class StatusBoard : Behavior {
	public string url = "https://example.com/";

	ulong _request;
	float _sinceShown;

	public string NetworkLine { get; private set; } = "";
	public float FrameMilliseconds { get; private set; }

	protected override void OnEnable() {
		Show("device", DescribeDevice());
		Show("battery", Battery.Read());
		FrameMilliseconds = 0f;
		_sinceShown = 0f;
		if (!NetHTTP.IsAvailable) {
			NetworkLine = "HTTPS: not in this build";
			Show("network", NetworkLine);
			return;
		}
		NetworkLine = "HTTPS: asking " + url;
		Show("network", NetworkLine);
		// answer delivered on a later frame, on this thread
		long start = Stopwatch.GetTimestamp();
		NetHTTPRequest request = new() { URL = url, TimeoutSeconds = 15f };
		_request = NetHTTP.Send(request, response => {
			_request = 0;
			if (!IsAlive) {
				return;
			}
			double milliseconds = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
			NetworkLine = response.Result == NetHTTPResult.Ok
							  ? string.Create(CultureInfo.InvariantCulture, $"HTTPS: {response.Status} from {response.URL} in {milliseconds:0} ms")
							  : $"HTTPS: no answer ({response.Error})";
			Show("network", NetworkLine);
		}, null);
	}

	protected override void OnDisable() {
		if (_request != 0) {
			NetHTTP.Cancel(_request);
			_request = 0;
		}
	}

	protected override void OnUpdate() {
		// smoothed (raw frame time too jumpy to read)
		float milliseconds = Time.UnscaledDeltaTime * 1000f;
		FrameMilliseconds = FrameMilliseconds == 0f ? milliseconds : FrameMilliseconds + (milliseconds - FrameMilliseconds) * 0.1f;
		_sinceShown += Time.UnscaledDeltaTime;
		if (_sinceShown >= 0.25f) {
			_sinceShown = 0f;
			float perSecond = FrameMilliseconds > 0f ? 1000f / FrameMilliseconds : 0f;
			Show("frame", string.Create(CultureInfo.InvariantCulture, $"frame: {FrameMilliseconds:0.0} ms ({perSecond:0} per second)"));
		}
	}

	void Show(string id, string text) {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel != null && panel.IsBuilt) {
			panel.FindElement(id).Text = text;
		}
	}

	static string DescribeDevice() {
		// report's 1st line has GPU + its Vulkan version
		string report = RenderSystem.BuildDeviceReport();
		int end = report.IndexOf('\n');
		return "GPU: " + (end < 0 ? report : report[..end]);
	}

	static unsafe class Battery {
		const int JNI_OK = 0;
		const int JNI_VERSION_1_6 = 0x00010006;

		// JavaVM/JNIEnv function tables, indexed in jni.h's order
		public static string Read() {
			NativeApplicationHandle handle = Application.NativeHandle;
			if (handle.javaVM == 0) {
				return "battery: read on a phone";
			}
			nint vm = (nint)handle.javaVM;
			nint* invoke = *(nint**)vm;
			nint env;
			if (((delegate* unmanaged<nint, nint*, int, int>)invoke[6])(vm, &env, JNI_VERSION_1_6) != JNI_OK) {
				return "battery: no Java VM";
			}
			nint* jni = *(nint**)env;
			var exceptionClear = (delegate* unmanaged<nint, void>)jni[17];
			var deleteLocalRef = (delegate* unmanaged<nint, nint, void>)jni[23];
			var getObjectClass = (delegate* unmanaged<nint, nint, nint>)jni[31];
			var getMethodID = (delegate* unmanaged<nint, nint, byte*, byte*, nint>)jni[33];
			var callObjectMethodA = (delegate* unmanaged<nint, nint, nint, long*, nint>)jni[36];
			var getStaticMethodID = (delegate* unmanaged<nint, nint, byte*, byte*, nint>)jni[113];
			var callStaticIntMethodA = (delegate* unmanaged<nint, nint, nint, long*, int>)jni[131];
			var newStringUTF = (delegate* unmanaged<nint, byte*, nint>)jni[167];
			var exceptionCheck = (delegate* unmanaged<nint, byte>)jni[228];

			// game classes loaded through app's class loader (not FindClass)
			nint loader = (nint)handle.classLoader;
			nint loaderClass = getObjectClass(env, loader);
			nint loadClass;
			nint name;
			fixed (byte* method = "loadClass"u8, signature = "(Ljava/lang/String;)Ljava/lang/Class;"u8,
				   className = "dev.shalltear.touchplayground.Battery"u8) {
				loadClass = getMethodID(env, loaderClass, method, signature);
				name = newStringUTF(env, className);
			}
			long* arguments = stackalloc long[1];
			arguments[0] = name;
			nint battery = callObjectMethodA(env, loader, loadClass, arguments);
			deleteLocalRef(env, name);
			deleteLocalRef(env, loaderClass);
			if (exceptionCheck(env) != 0 || battery == 0) {
				// Battery.java is in Android/src (compiled by Gradle builds only)
				exceptionClear(env);
				return "battery: build the PhoneLibraries profile (Gradle) to read it";
			}
			nint level;
			fixed (byte* method = "level"u8, signature = "(Landroid/app/Activity;)I"u8) {
				level = getStaticMethodID(env, battery, method, signature);
			}
			arguments[0] = (nint)handle.activity;
			int percent = level != 0 ? callStaticIntMethodA(env, battery, level, arguments) : -1;
			if (exceptionCheck(env) != 0) {
				exceptionClear(env);
				percent = -1;
			}
			deleteLocalRef(env, battery);
			return percent < 0 ? "battery: unknown" : string.Create(CultureInfo.InvariantCulture, $"battery: {percent}%");
		}
	}
}
