package dev.shalltear.player;

import android.text.Editable;
import android.view.inputmethod.BaseInputConnection;

final class PlayerInputConnection extends BaseInputConnection {
	private final PlayerView view;
	private final Editable text;
	private int batch;

	PlayerInputConnection(PlayerView view, Editable text) {
		super(view, true);
		this.view = view;
		this.text = text;
	}

	@Override
	public Editable getEditable() {
		return text;
	}

	@Override
	public boolean beginBatchEdit() {
		++batch;
		return true;
	}

	@Override
	public boolean endBatchEdit() {
		if (batch > 0 && --batch == 0) {
			view.reportText();
		}
		return batch > 0;
	}

	@Override
	public boolean commitText(CharSequence value, int newCursorPosition) {
		return changed(super.commitText(value, newCursorPosition));
	}

	@Override
	public boolean setComposingText(CharSequence value, int newCursorPosition) {
		return changed(super.setComposingText(value, newCursorPosition));
	}

	@Override
	public boolean setComposingRegion(int start, int end) {
		return changed(super.setComposingRegion(start, end));
	}

	@Override
	public boolean finishComposingText() {
		return changed(super.finishComposingText());
	}

	@Override
	public boolean deleteSurroundingText(int beforeLength, int afterLength) {
		return changed(super.deleteSurroundingText(beforeLength, afterLength));
	}

	@Override
	public boolean deleteSurroundingTextInCodePoints(int beforeLength, int afterLength) {
		return changed(super.deleteSurroundingTextInCodePoints(beforeLength, afterLength));
	}

	@Override
	public boolean setSelection(int start, int end) {
		return changed(super.setSelection(start, end));
	}

	@Override
	public boolean performEditorAction(int actionCode) {
		view.submitText();
		return true;
	}

	private boolean changed(boolean result) {
		if (batch == 0) {
			view.reportText();
		}
		return result;
	}
}
