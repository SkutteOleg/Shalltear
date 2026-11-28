package dev.shalltear.player;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.res.AssetManager;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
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

	// must match TouchAction and MouseAction in AndroidBridge.h
	static final int TOUCH_DOWN = 0;
	static final int TOUCH_MOVE = 1;
	static final int TOUCH_UP = 2;
	static final int TOUCH_CANCEL = 3;
	static final int MOUSE_MOVE = 0;
	static final int MOUSE_PRESS = 1;
	static final int MOUSE_RELEASE = 2;
	static final int MOUSE_SCROLL = 3;
	static final int MOUSE_RELATIVE = 4;

	private PlayerBridge() {
	}

	static native void nativeStart(Activity activity, AssetManager assets, String filesDirectory, String[] arguments);

	static native void nativeLifecycle(int kind, int value);

	static native void nativeSurfaceCreated(Surface surface);

	static native void nativeSurfaceChanged(Surface surface, int format, int width, int height);

	static native void nativeSurfaceDestroyed();

	static native void nativeTouch(int action, int pointer, float x, float y, float pressure);

	static native void nativeKey(boolean down, int keyCode, int scanCode, int metaState, int repeat, int character);

	static native void nativeMouse(int action, int button, float x, float y, float horizontal, float vertical);

	static native void nativeGamepadDevice(int device, boolean connected);

	static native void nativeGamepadKey(int device, int keyCode, boolean down);

	static native void nativeGamepadAxes(int device, float leftX, float leftY, float rightX, float rightY, float leftTrigger,
		float rightTrigger, float hatX, float hatY);

	static native void nativeTextState(String text, int selectionStart, int selectionEnd, int composingStart, int composingEnd, long stamp);

	static native void nativeTextSubmit();

	static void textBegin(Activity activity, int kind, boolean multiline, String text, int selectionStart, int selectionEnd, long count) {
		activity.runOnUiThread(() -> view(activity).beginText(kind, multiline, text, selectionStart, selectionEnd, count));
	}

	static void textSetState(Activity activity, String text, int selectionStart, int selectionEnd, long count) {
		activity.runOnUiThread(() -> view(activity).setTextState(text, selectionStart, selectionEnd, count));
	}

	static void textEnd(Activity activity) {
		activity.runOnUiThread(() -> view(activity).endText());
	}

	private static PlayerView view(Activity activity) {
		return ((PlayerActivity) activity).view();
	}

	static void capturePointer(Activity activity, boolean captured) {
		activity.runOnUiThread(() -> view(activity).capturePointer(captured));
	}

	static boolean isGamepad(InputDevice device) {
		if (device == null || device.isVirtual()) {
			return false;
		}
		int sources = device.getSources();
		return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
			|| (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
	}

	static void announceDevice(int id) {
		nativeGamepadDevice(id, isGamepad(InputDevice.getDevice(id)));
	}

	static float refreshRate(Activity activity) {
		Display display = activity.getDisplay();
		return display != null ? display.getRefreshRate() : 0.0f;
	}

	static void finish(Activity activity) {
		activity.runOnUiThread(activity::finish);
	}

	static boolean setClipboardText(Activity activity, String text) {
		ClipboardManager clipboard = activity.getSystemService(ClipboardManager.class);
		if (clipboard == null) {
			return false;
		}
		clipboard.setPrimaryClip(ClipData.newPlainText("text", text));
		return true;
	}

	static String clipboardText(Activity activity) {
		ClipboardManager clipboard = activity.getSystemService(ClipboardManager.class);
		ClipData clip = clipboard != null ? clipboard.getPrimaryClip() : null;
		if (clip == null || clip.getItemCount() == 0) {
			return "";
		}
		CharSequence text = clip.getItemAt(0).coerceToText(activity);
		return text != null ? text.toString() : "";
	}

	static void onGameExited(Activity activity, int code) {
		Log.i("Shalltear", "[Application] game exited with code " + code);
		activity.runOnUiThread(() -> {
			activity.finishAndRemoveTask();
			new Handler(Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
		});
	}
}
