package dev.shalltear.player;

import android.content.Context;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

final class PlayerView extends SurfaceView implements SurfaceHolder.Callback2 {
	PlayerView(Context context) {
		super(context);
		getHolder().addCallback(this);
		setFocusable(true);
		setFocusableInTouchMode(true);
	}

	@Override
	public void surfaceCreated(SurfaceHolder holder) {
		PlayerBridge.nativeSurfaceCreated(holder.getSurface());
	}

	@Override
	public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
		PlayerBridge.nativeSurfaceChanged(holder.getSurface(), format, width, height);
	}

	@Override
	public void surfaceDestroyed(SurfaceHolder holder) {
		PlayerBridge.nativeSurfaceDestroyed();
	}

	@Override
	public void surfaceRedrawNeeded(SurfaceHolder holder) {
	}
}
