using System;
using System.Collections.Generic;
using System.Globalization;

using Shalltear;

// a dot under each finger, a color per finger
public sealed class FingerPaint : Behavior {
	public float dotSizePx = 28f;
	// oldest dot removed once there are more
	public int maxDots = 600;

	static readonly string[] _palette = { "#f24d40", "#40a6f2", "#59d966", "#facc33", "#bf73f2", "#f28c33" };

	readonly List<UIElement> _dots = new();
	UIElement _canvas;

	public int DotCount => _dots.Count;

	protected override void OnEnable() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel == null || !panel.IsBuilt) {
			Log.Warn("TouchPlayground", "FingerPaint needs a UIPanelRenderer above it on the same object");
			return;
		}
		_canvas = panel.FindElement("canvas");
		panel.FindElement("clear").SetHandler(UIEvent.Click, click => Clear());
	}

	protected override void OnDisable() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel != null && panel.IsBuilt) {
			panel.FindElement("clear").SetHandler(UIEvent.Click, null);
		}
		_dots.Clear();
	}

	protected override void OnUpdate() {
		if (!_canvas.IsValid) {
			return;
		}
		Span<Touch> touches = stackalloc Touch[10];
		int count = Math.Min(Input.GetTouches(touches), touches.Length);
		// a finger has 1 id from touch down to lift
		for (int index = 0; index < count; ++index) {
			if (touches[index].phase == TouchPhase.Began || touches[index].phase == TouchPhase.Moved) {
				AddDot(touches[index].positionPx, touches[index].id);
			}
		}
		// a desktop has no touches. Mouse used as finger 0
		if (count == 0 && Input.IsMouseButtonDown(MouseButton.Left)) {
			AddDot(Input.MousePosition, 0);
		}
	}

	void AddDot(Vec2I positionPx, uint finger) {
		// a percent of the screen is right at any UI scale
		float width = Math.Max(Screen.Width, 1);
		float height = Math.Max(Screen.Height, 1);
		UIElement dot = _canvas.CreateChild();
		dot.SetStyle("position", "absolute");
		dot.SetStyle("left", Percent(positionPx.x / width));
		dot.SetStyle("top", Percent(positionPx.y / height));
		dot.SetStyle("margin-left", Pixels(-dotSizePx * 0.5f));
		dot.SetStyle("margin-top", Pixels(-dotSizePx * 0.5f));
		dot.SetStyle("width", Pixels(dotSizePx));
		dot.SetStyle("height", Pixels(dotSizePx));
		dot.SetStyle("border-radius", Pixels(dotSizePx * 0.5f));
		dot.SetStyle("background-color", _palette[finger % _palette.Length]);
		dot.SetStyle("pointer-events", "none");
		_dots.Add(dot);
		if (_dots.Count > maxDots) {
			_dots[0].Destroy();
			_dots.RemoveAt(0);
		}
	}

	void Clear() {
		if (_canvas.IsValid) {
			_canvas.ClearChildren();
		}
		_dots.Clear();
	}

	static string Percent(float fraction) {
		return (fraction * 100f).ToString("0.###", CultureInfo.InvariantCulture) + "%";
	}

	static string Pixels(float pixels) {
		return pixels.ToString("0.###", CultureInfo.InvariantCulture) + "px";
	}
}
