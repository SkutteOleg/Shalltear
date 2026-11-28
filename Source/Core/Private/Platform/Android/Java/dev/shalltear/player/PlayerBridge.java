package dev.shalltear.player;

import android.app.Activity;
import android.content.res.AssetManager;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;
import android.view.Display;
import android.view.Surface;

final class PlayerBridge {
	// must match RecordKind in AndroidBridge.h
	static final int START = 1;
	static final int RESUME = 2;
	static final int PAUSE = 3;
	static final int STOP = 4;
	static final int DESTROY = 5;
	static final int FOCUS = 6;
	static final int TRIM_MEMORY = 7;
	static final int CONFIGURATION = 8;
	static final int BACK = 9;

	private PlayerBridge() {
	}

	static native void nativeStart(Activity activity, AssetManager assets, String filesDirectory, String[] arguments);

	static native void nativeLifecycle(int kind, int value);

	static native void nativeSurfaceCreated(Surface surface);

	static native void nativeSurfaceChanged(Surface surface, int format, int width, int height);

	static native void nativeSurfaceDestroyed();

	static float refreshRate(Activity activity) {
		Display display = activity.getDisplay();
		return display != null ? display.getRefreshRate() : 0.0f;
	}

	static void finish(Activity activity) {
		activity.runOnUiThread(activity::finish);
	}

	static void onGameExited(Activity activity, int code) {
		Log.i("Shalltear", "[Application] game exited with code " + code);
		activity.runOnUiThread(() -> {
			activity.finishAndRemoveTask();
			new Handler(Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
		});
	}
}
