package dev.shalltear.player;

import android.content.Context;
import android.graphics.Insets;
import android.text.InputType;
import android.text.Selection;
import android.text.SpannableStringBuilder;
import android.text.method.TextKeyListener;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.RoundedCorner;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

final class PlayerView extends SurfaceView implements SurfaceHolder.Callback2 {
	// must match TextInputKind in TextInput.h
	private static final int KIND_NUMBER = 1;
	private static final int KIND_DECIMAL = 2;
	private static final int KIND_EMAIL = 3;
	private static final int KIND_URL = 4;
	private static final int KIND_PASSWORD = 5;

	private final SpannableStringBuilder text = new SpannableStringBuilder();
	private boolean textActive;
	private int textKind;
	private boolean textMultiline;
	private long textCount;

	private static final int SAFE_TYPES = WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime();

	private boolean pointerCaptured;

	PlayerView(Context context) {
		super(context);
		getHolder().addCallback(this);
		setFocusable(true);
		setFocusableInTouchMode(true);
		setOnApplyWindowInsetsListener((view, insets) -> {
			postInsets(insets);
			return insets;
		});
	}

	private static void postInsets(WindowInsets insets) {
		Insets safe = insets.getInsets(SAFE_TYPES);
		int left = safe.left;
		int top = safe.top;
		int right = safe.right;
		int bottom = safe.bottom;
		int[] corners = {RoundedCorner.POSITION_TOP_LEFT, RoundedCorner.POSITION_TOP_RIGHT, RoundedCorner.POSITION_BOTTOM_RIGHT,
			RoundedCorner.POSITION_BOTTOM_LEFT};
		for (int position : corners) {
			RoundedCorner corner = insets.getRoundedCorner(position);
			if (corner == null) {
				continue;
			}
			// rectangle corner touching arc at 45 degrees
			int clear = (int) Math.ceil(corner.getRadius() * (1.0 - Math.sqrt(0.5)));
			boolean atTop = position == RoundedCorner.POSITION_TOP_LEFT || position == RoundedCorner.POSITION_TOP_RIGHT;
			boolean atLeft = position == RoundedCorner.POSITION_TOP_LEFT || position == RoundedCorner.POSITION_BOTTOM_LEFT;
			if (atTop) {
				top = Math.max(top, clear);
			} else {
				bottom = Math.max(bottom, clear);
			}
			if (atLeft) {
				left = Math.max(left, clear);
			} else {
				right = Math.max(right, clear);
			}
		}
		PlayerBridge.nativeInsets(left, top, right, bottom);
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

	@Override
	public boolean onTouchEvent(MotionEvent event) {
		switch (event.getActionMasked()) {
		case MotionEvent.ACTION_DOWN:
		case MotionEvent.ACTION_POINTER_DOWN:
			touch(event, event.getActionIndex(), PlayerBridge.TOUCH_DOWN);
			return true;
		case MotionEvent.ACTION_MOVE:
			for (int index = 0; index < event.getPointerCount(); ++index) {
				touch(event, index, PlayerBridge.TOUCH_MOVE);
			}
			return true;
		case MotionEvent.ACTION_UP:
		case MotionEvent.ACTION_POINTER_UP:
			touch(event, event.getActionIndex(), PlayerBridge.TOUCH_UP);
			return true;
		case MotionEvent.ACTION_CANCEL:
			for (int index = 0; index < event.getPointerCount(); ++index) {
				touch(event, index, PlayerBridge.TOUCH_CANCEL);
			}
			return true;
		default:
			return super.onTouchEvent(event);
		}
	}

	@Override
	public boolean onGenericMotionEvent(MotionEvent event) {
		if (event.isFromSource(InputDevice.SOURCE_JOYSTICK) && event.getActionMasked() == MotionEvent.ACTION_MOVE) {
			PlayerBridge.nativeGamepadAxes(event.getDeviceId(), event.getAxisValue(MotionEvent.AXIS_X), event.getAxisValue(MotionEvent.AXIS_Y),
				event.getAxisValue(MotionEvent.AXIS_Z), event.getAxisValue(MotionEvent.AXIS_RZ),
				Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE)),
				Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS)),
				event.getAxisValue(MotionEvent.AXIS_HAT_X), event.getAxisValue(MotionEvent.AXIS_HAT_Y));
			return true;
		}
		if (event.isFromSource(InputDevice.SOURCE_MOUSE)) {
			switch (event.getActionMasked()) {
			case MotionEvent.ACTION_HOVER_MOVE:
				PlayerBridge.nativeMouse(PlayerBridge.MOUSE_MOVE, 0, event.getX(), event.getY(), 0.0f, 0.0f);
				return true;
			case MotionEvent.ACTION_SCROLL:
				PlayerBridge.nativeMouse(PlayerBridge.MOUSE_SCROLL, 0, event.getX(), event.getY(),
					event.getAxisValue(MotionEvent.AXIS_HSCROLL), event.getAxisValue(MotionEvent.AXIS_VSCROLL));
				return true;
			case MotionEvent.ACTION_BUTTON_PRESS:
				PlayerBridge.nativeMouse(PlayerBridge.MOUSE_PRESS, event.getActionButton(), event.getX(), event.getY(), 0.0f, 0.0f);
				return true;
			case MotionEvent.ACTION_BUTTON_RELEASE:
				PlayerBridge.nativeMouse(PlayerBridge.MOUSE_RELEASE, event.getActionButton(), event.getX(), event.getY(), 0.0f, 0.0f);
				return true;
			default:
				break;
			}
		}
		return super.onGenericMotionEvent(event);
	}

	@Override
	public boolean onCapturedPointerEvent(MotionEvent event) {
		switch (event.getActionMasked()) {
		case MotionEvent.ACTION_MOVE:
		case MotionEvent.ACTION_HOVER_MOVE:
			float x = event.getX();
			float y = event.getY();
			for (int index = 0; index < event.getHistorySize(); ++index) {
				x += event.getHistoricalX(index);
				y += event.getHistoricalY(index);
			}
			PlayerBridge.nativeMouse(PlayerBridge.MOUSE_RELATIVE, 0, x, y, 0.0f, 0.0f);
			return true;
		case MotionEvent.ACTION_BUTTON_PRESS:
			PlayerBridge.nativeMouse(PlayerBridge.MOUSE_PRESS, event.getActionButton(), 0.0f, 0.0f, 0.0f, 0.0f);
			return true;
		case MotionEvent.ACTION_BUTTON_RELEASE:
			PlayerBridge.nativeMouse(PlayerBridge.MOUSE_RELEASE, event.getActionButton(), 0.0f, 0.0f, 0.0f, 0.0f);
			return true;
		case MotionEvent.ACTION_SCROLL:
			PlayerBridge.nativeMouse(PlayerBridge.MOUSE_SCROLL, 0, 0.0f, 0.0f, event.getAxisValue(MotionEvent.AXIS_HSCROLL),
				event.getAxisValue(MotionEvent.AXIS_VSCROLL));
			return true;
		default:
			return false;
		}
	}

	@Override
	public void onWindowFocusChanged(boolean focused) {
		super.onWindowFocusChanged(focused);
		if (focused && pointerCaptured) {
			requestPointerCapture();
		}
	}

	void capturePointer(boolean captured) {
		pointerCaptured = captured;
		if (!captured) {
			releasePointerCapture();
		} else if (hasWindowFocus()) {
			requestPointerCapture();
		}
	}

	@Override
	public boolean dispatchKeyEvent(KeyEvent event) {
		int action = event.getAction();
		int code = event.getKeyCode();
		if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) {
			return super.dispatchKeyEvent(event);
		}
		boolean down = action == KeyEvent.ACTION_DOWN;
		// back key dispatched only while predictive back is off
		if (code == KeyEvent.KEYCODE_BACK) {
			if (!down && !event.isCanceled()) {
				PlayerBridge.nativeLifecycle(PlayerBridge.BACK, 0);
			}
			return true;
		}
		if (event.isSystem()) {
			return super.dispatchKeyEvent(event);
		}
		boolean dpad = code >= KeyEvent.KEYCODE_DPAD_UP && code <= KeyEvent.KEYCODE_DPAD_RIGHT;
		if ((KeyEvent.isGamepadButton(code) || dpad) && PlayerBridge.isGamepad(event.getDevice())) {
			if (event.getRepeatCount() == 0) {
				PlayerBridge.nativeGamepadKey(event.getDeviceId(), code, down);
			}
			return true;
		}
		if (textActive && textKey(event, code, down)) {
			return true;
		}
		PlayerBridge.nativeKey(down, code, event.getScanCode(), event.getMetaState(), event.getRepeatCount(), down ? event.getUnicodeChar() : 0);
		return true;
	}

	@Override
	public boolean onCheckIsTextEditor() {
		return textActive;
	}

	@Override
	public InputConnection onCreateInputConnection(EditorInfo info) {
		if (!textActive) {
			return null;
		}
		info.inputType = inputType();
		info.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI
			| (textMultiline ? EditorInfo.IME_ACTION_NONE : EditorInfo.IME_ACTION_DONE);
		info.initialSelStart = Selection.getSelectionStart(text);
		info.initialSelEnd = Selection.getSelectionEnd(text);
		info.setInitialSurroundingText(text);
		return new PlayerInputConnection(this, text);
	}

	void beginText(int kind, boolean multiline, String value, int selectionStart, int selectionEnd, long count) {
		textActive = true;
		textKind = kind;
		textMultiline = multiline;
		textCount = count;
		replaceText(value, selectionStart, selectionEnd);
		InputMethodManager methods = inputMethods();
		requestFocus();
		methods.restartInput(this);
		methods.showSoftInput(this, 0);
	}

	void setTextState(String value, int selectionStart, int selectionEnd, long count) {
		if (!textActive) {
			return;
		}
		textCount = count;
		if (!value.contentEquals(text)) {
			replaceText(value, selectionStart, selectionEnd);
			inputMethods().restartInput(this);
			return;
		}
		Selection.setSelection(text, clamp(selectionStart), clamp(selectionEnd));
		inputMethods().updateSelection(this, Selection.getSelectionStart(text), Selection.getSelectionEnd(text),
			BaseInputConnection.getComposingSpanStart(text), BaseInputConnection.getComposingSpanEnd(text));
	}

	void endText() {
		if (!textActive) {
			return;
		}
		textActive = false;
		InputMethodManager methods = inputMethods();
		methods.hideSoftInputFromWindow(getWindowToken(), 0);
		methods.restartInput(this);
	}

	void reportText() {
		if (textActive) {
			PlayerBridge.nativeTextState(text.toString(), Selection.getSelectionStart(text), Selection.getSelectionEnd(text),
				BaseInputConnection.getComposingSpanStart(text), BaseInputConnection.getComposingSpanEnd(text), textCount);
		}
	}

	void submitText() {
		if (textActive) {
			PlayerBridge.nativeTextSubmit();
		}
	}

	private boolean textKey(KeyEvent event, int code, boolean down) {
		if (!textMultiline && (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER)) {
			if (down && event.getRepeatCount() == 0) {
				submitText();
			}
			return true;
		}
		TextKeyListener listener = TextKeyListener.getInstance();
		boolean edited = down ? listener.onKeyDown(this, text, code, event) : listener.onKeyUp(this, text, code, event);
		if (edited) {
			reportText();
		}
		return edited;
	}

	private int inputType() {
		switch (textKind) {
		case KIND_NUMBER:
			return InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_SIGNED;
		case KIND_DECIMAL:
			return InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_SIGNED | InputType.TYPE_NUMBER_FLAG_DECIMAL;
		case KIND_EMAIL:
			return InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS;
		case KIND_URL:
			return InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
		case KIND_PASSWORD:
			return InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
		default:
			return InputType.TYPE_CLASS_TEXT | (textMultiline ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : 0);
		}
	}

	private void replaceText(String value, int selectionStart, int selectionEnd) {
		BaseInputConnection.removeComposingSpans(text);
		text.replace(0, text.length(), value);
		Selection.setSelection(text, clamp(selectionStart), clamp(selectionEnd));
	}

	private int clamp(int offset) {
		return Math.max(0, Math.min(offset, text.length()));
	}

	private InputMethodManager inputMethods() {
		return getContext().getSystemService(InputMethodManager.class);
	}

	private static void touch(MotionEvent event, int index, int action) {
		float x = event.getX(index);
		float y = event.getY(index);
		if (event.getToolType(index) == MotionEvent.TOOL_TYPE_MOUSE) {
			if (action == PlayerBridge.TOUCH_MOVE) {
				PlayerBridge.nativeMouse(PlayerBridge.MOUSE_MOVE, 0, x, y, 0.0f, 0.0f);
			}
			return;
		}
		PlayerBridge.nativeTouch(action, event.getPointerId(index), x, y, event.getPressure(index));
	}
}
