package dev.shalltear.player;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Bundle;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;
import java.util.Arrays;

public class PlayerActivity extends Activity {
	private static final String LIBRARY = "ShalltearPlayer";

	private PlayerView view;

	private final OnBackInvokedCallback back = () -> PlayerBridge.nativeLifecycle(PlayerBridge.BACK, 0);

	private final InputManager.InputDeviceListener devices = new InputManager.InputDeviceListener() {
		@Override
		public void onInputDeviceAdded(int id) {
			PlayerBridge.announceDevice(id);
		}

		@Override
		public void onInputDeviceRemoved(int id) {
			PlayerBridge.nativeGamepadDevice(id, false);
		}

		@Override
		public void onInputDeviceChanged(int id) {
			PlayerBridge.announceDevice(id);
		}
	};

	@Override
	protected void onCreate(Bundle state) {
		super.onCreate(state);
		System.loadLibrary(library(getIntent()));
		view = new PlayerView(this);
		setContentView(view);
		layOutEdgeToEdge();
		hideSystemBars();
		getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, back);
		InputManager input = getSystemService(InputManager.class);
		input.registerInputDeviceListener(devices, null);
		for (int id : input.getInputDeviceIds()) {
			PlayerBridge.announceDevice(id);
		}
		PlayerBridge.nativeStart(this, getAssets(), getFilesDir().getAbsolutePath(), startArguments(getIntent()));
	}

	@Override
	protected void onStart() {
		super.onStart();
		PlayerBridge.nativeLifecycle(PlayerBridge.START, 0);
	}

	@Override
	protected void onResume() {
		super.onResume();
		PlayerBridge.nativeLifecycle(PlayerBridge.RESUME, 0);
	}

	@Override
	protected void onPause() {
		PlayerBridge.nativeLifecycle(PlayerBridge.PAUSE, 0);
		super.onPause();
	}

	@Override
	protected void onStop() {
		PlayerBridge.nativeLifecycle(PlayerBridge.STOP, 0);
		super.onStop();
	}

	@Override
	protected void onDestroy() {
		getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(back);
		getSystemService(InputManager.class).unregisterInputDeviceListener(devices);
		PlayerBridge.nativeLifecycle(PlayerBridge.DESTROY, isFinishing() ? 1 : 0);
		PlayerBridge.onActivityDestroyed();
		super.onDestroy();
	}

	@Override
	public void onWindowFocusChanged(boolean focused) {
		super.onWindowFocusChanged(focused);
		if (focused) {
			hideSystemBars();
		}
		PlayerBridge.nativeLifecycle(PlayerBridge.FOCUS, focused ? 1 : 0);
	}

	@Override
	public void onTrimMemory(int level) {
		super.onTrimMemory(level);
		PlayerBridge.nativeLifecycle(PlayerBridge.TRIM_MEMORY, level);
	}

	@Override
	public void onConfigurationChanged(Configuration configuration) {
		super.onConfigurationChanged(configuration);
		PlayerBridge.nativeLifecycle(PlayerBridge.CONFIGURATION, configuration.densityDpi);
	}

	@Override
	public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
		super.onRequestPermissionsResult(code, permissions, results);
		if (code == PlayerBridge.PERMISSION_REQUEST) {
			PlayerBridge.answerPermissions(permissions, results);
		}
	}

	PlayerView view() {
		return view;
	}

	@SuppressWarnings("deprecation")
	private void layOutEdgeToEdge() {
		// edge to edge by default from Android 15 (API 35)
		if (Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM) {
			getWindow().setDecorFitsSystemWindows(false);
		}
		WindowManager.LayoutParams layout = getWindow().getAttributes();
		layout.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
		getWindow().setAttributes(layout);
	}

	private void hideSystemBars() {
		WindowInsetsController controller = getWindow().getInsetsController();
		if (controller != null) {
			controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
			controller.hide(WindowInsets.Type.systemBars());
		}
	}

	// another lib only when debuggable (intents may come from other apps)
	private String library(Intent intent) {
		String requested = intent.getStringExtra("lib");
		boolean debuggable = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
		return requested != null && debuggable ? requested : LIBRARY;
	}

	private String[] startArguments(Intent intent) {
		String[] given = arguments(intent);
		if (!logFileWanted()) {
			return given;
		}
		String[] all = Arrays.copyOf(given, given.length + 1);
		all[given.length] = "--log-file";
		return all;
	}

	private boolean logFileWanted() {
		try {
			Bundle meta = getPackageManager()
				.getActivityInfo(getComponentName(), PackageManager.ComponentInfoFlags.of(PackageManager.GET_META_DATA))
				.metaData;
			return meta != null && meta.getBoolean("dev.shalltear.logFile", false);
		} catch (PackageManager.NameNotFoundException missing) {
			return false;
		}
	}

	private static String[] arguments(Intent intent) {
		String text = intent.getStringExtra("args");
		return text == null || text.trim().isEmpty() ? new String[0] : text.trim().split("\\s+");
	}
}
