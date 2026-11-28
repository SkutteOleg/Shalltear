package dev.shalltear.touchplayground;

import android.app.Activity;
import android.content.Context;
import android.os.BatteryManager;

// level called by StatusBoard.cpp through JNI
public final class Battery {
	private Battery() {
	}

	public static int level(Activity activity) {
		BatteryManager manager = (BatteryManager) activity.getSystemService(Context.BATTERY_SERVICE);
		return manager == null ? -1 : manager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
	}
}
