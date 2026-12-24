package dev.shalltear.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.Surface;
import android.view.WindowManager;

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

	// must match ScreenOrientation in Screen.h
	static final int PORTRAIT = 0;
	static final int PORTRAIT_UPSIDE_DOWN = 1;
	static final int LANDSCAPE_LEFT = 2;
	static final int LANDSCAPE_RIGHT = 3;

	// must match PermissionStatus in Permissions.h
	static final int GRANTED = 0;
	static final int DENIED = 1;
	static final int NOT_ASKED = 2;

	static final int PERMISSION_REQUEST = 0x534c;
	private static final String ASKED_PERMISSIONS = "dev.shalltear.permissions";
	private static String pendingPermission;
	private static int openDialogs;
	private static Runnable exit;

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

	static native void nativeInsets(int left, int top, int right, int bottom);

	static native void nativePermissionAnswered(String name, boolean granted);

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

	static int orientation(Activity activity) {
		Display display = activity.getDisplay();
		int rotation = display != null ? display.getRotation() : Surface.ROTATION_0;
		boolean landscape = activity.getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
		boolean turned = rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_270;
		if (landscape == turned) {
			switch (rotation) {
			case Surface.ROTATION_90:
				return LANDSCAPE_LEFT;
			case Surface.ROTATION_180:
				return PORTRAIT_UPSIDE_DOWN;
			case Surface.ROTATION_270:
				return LANDSCAPE_RIGHT;
			default:
				return PORTRAIT;
			}
		}
		switch (rotation) {
		case Surface.ROTATION_90:
			return PORTRAIT_UPSIDE_DOWN;
		case Surface.ROTATION_180:
			return LANDSCAPE_RIGHT;
		case Surface.ROTATION_270:
			return PORTRAIT;
		default:
			return LANDSCAPE_LEFT;
		}
	}

	static void setOrientation(Activity activity, int orientation) {
		int requested;
		switch (orientation) {
		case PORTRAIT:
			requested = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
			break;
		case PORTRAIT_UPSIDE_DOWN:
			requested = ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT;
			break;
		case LANDSCAPE_LEFT:
			requested = ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE;
			break;
		case LANDSCAPE_RIGHT:
			requested = ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE;
			break;
		default:
			requested = declaredRotation(activity);
			break;
		}
		activity.runOnUiThread(() -> activity.setRequestedOrientation(requested));
	}

	private static int declaredRotation(Activity activity) {
		try {
			int declared = activity.getPackageManager().getActivityInfo(activity.getComponentName(), 0).screenOrientation;
			switch (declared) {
			case ActivityInfo.SCREEN_ORIENTATION_SENSOR:
			case ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE:
			case ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT:
			case ActivityInfo.SCREEN_ORIENTATION_USER:
			case ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE:
			case ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT:
			case ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR:
			case ActivityInfo.SCREEN_ORIENTATION_FULL_USER:
				return declared;
			default:
				return ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
			}
		} catch (PackageManager.NameNotFoundException error) {
			return ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
		}
	}

	static void setKeepAwake(Activity activity, boolean keepAwake) {
		activity.runOnUiThread(() -> {
			if (keepAwake) {
				activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
			} else {
				activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
			}
		});
	}

	private static Vibrator vibrator(Activity activity) {
		VibratorManager manager = activity.getSystemService(VibratorManager.class);
		return manager != null ? manager.getDefaultVibrator() : null;
	}

	static boolean hasVibrator(Activity activity) {
		Vibrator vibrator = vibrator(activity);
		return vibrator != null && vibrator.hasVibrator();
	}

	static void vibrate(Activity activity, long milliseconds, int amplitude) {
		Vibrator vibrator = vibrator(activity);
		if (vibrator == null || !vibrator.hasVibrator()) {
			return;
		}
		int level = vibrator.hasAmplitudeControl() ? Math.max(1, Math.min(255, amplitude)) : VibrationEffect.DEFAULT_AMPLITUDE;
		try {
			vibrator.vibrate(VibrationEffect.createOneShot(milliseconds, level));
		} catch (SecurityException error) {
			Log.w("Shalltear", "[Application] couldn't vibrate (the manifest lacks android.permission.VIBRATE)");
		}
	}

	static void cancelVibration(Activity activity) {
		Vibrator vibrator = vibrator(activity);
		if (vibrator != null) {
			vibrator.cancel();
		}
	}

	static int permissionStatus(Activity activity, String name) {
		if (activity.checkSelfPermission(name) == PackageManager.PERMISSION_GRANTED) {
			return GRANTED;
		}
		boolean asked = activity.getSharedPreferences(ASKED_PERMISSIONS, Context.MODE_PRIVATE).getBoolean(name, false);
		return asked ? DENIED : NOT_ASKED;
	}

	static void requestPermission(Activity activity, String name) {
		activity.getSharedPreferences(ASKED_PERMISSIONS, Context.MODE_PRIVATE).edit().putBoolean(name, true).apply();
		activity.runOnUiThread(() -> {
			pendingPermission = name;
			activity.requestPermissions(new String[] {name}, PERMISSION_REQUEST);
		});
	}

	static void answerPermissions(String[] names, int[] results) {
		if (names.length == 0 && pendingPermission != null) {
			nativePermissionAnswered(pendingPermission, false);
		}
		for (int index = 0; index < names.length && index < results.length; ++index) {
			nativePermissionAnswered(names[index], results[index] == PackageManager.PERMISSION_GRANTED);
		}
		pendingPermission = null;
	}

	static boolean openURL(Activity activity, String url) {
		try {
			activity.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
			return true;
		} catch (ActivityNotFoundException | SecurityException error) {
			return false;
		}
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

	static void showErrorDialog(Activity activity, String title, String text) {
		activity.runOnUiThread(() -> {
			if (activity.isFinishing() || activity.isDestroyed()) {
				return;
			}
			++openDialogs;
			new AlertDialog.Builder(activity)
				.setTitle(title)
				.setMessage(text)
				.setPositiveButton(android.R.string.ok, null)
				.setOnDismissListener((dialog) -> {
					--openDialogs;
					exitOnceRead();
				})
				.show();
		});
	}

	private static void exitOnceRead() {
		if (exit != null && openDialogs == 0) {
			exit.run();
		}
	}

	// no onDismiss for dialogs of a destroyed activity
	static void onActivityDestroyed() {
		openDialogs = 0;
		exitOnceRead();
	}

	static void onGameExited(Activity activity, int code) {
		Log.i("Shalltear", "[Application] game exited with code " + code);
		activity.runOnUiThread(() -> {
			exit = () -> {
				activity.finishAndRemoveTask();
				new Handler(Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
			};
			exitOnceRead();
		});
	}
}
