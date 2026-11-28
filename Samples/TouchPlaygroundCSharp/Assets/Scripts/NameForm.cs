using System;
using System.Globalization;

using Shalltear;

// a name from the soft keyboard, greeted clear of notches
public sealed class NameForm : Behavior {
	UIElement _field;
	RectI _safeArea;

	public string Greeted { get; private set; } = "";
	public UIElement Field => _field;

	protected override void OnEnable() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel == null || !panel.IsBuilt) {
			Log.Warn("TouchPlayground", "NameForm needs a UIPanelRenderer above it on the same object");
			return;
		}
		// made in code (a document has no tag for a text field)
		_field = panel.FindElement("field").CreateChild();
		_field.SetStyle("font-size", "32px");
		_field.SetStyle("padding", "8px");
		_field.SetStyle("min-width", "320px");
		_field.SetStyle("border-width", "2px");
		_field.SetStyle("border-color", "#7a8699");
		_field.SetStyle("border-radius", "6px");
		_field.SetStyle("background-color", "#1c2230");
		_field.Focusable = true;
		_field.TextInput = true;
		_field.SetTextInputKind(TextInputKind.Text);
		_field.SetHandler(UIEvent.TextCommit, commit => Greet(commit.Text));
		_safeArea = default;
	}

	protected override void OnDisable() {
		if (_field.IsValid) {
			_field.SetHandler(UIEvent.TextCommit, null);
		}
	}

	protected override void OnUpdate() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		RectI safe = Screen.SafeArea;
		if (panel == null || !panel.IsBuilt || (safe.position == _safeArea.position && safe.size == _safeArea.size)) {
			return;
		}
		// safe area is in screen pixels (percents right at any UI scale)
		_safeArea = safe;
		float width = Math.Max(Screen.Width, 1);
		float height = Math.Max(Screen.Height, 1);
		UIElement hud = panel.FindElement("hud");
		hud.SetStyle("position", "absolute");
		hud.SetStyle("left", Percent(safe.position.x / width));
		hud.SetStyle("top", Percent(safe.position.y / height));
		hud.SetStyle("width", Percent(safe.size.x / width));
		hud.SetStyle("height", Percent(safe.size.y / height));
	}

	void Greet(string name) {
		Greeted = name;
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel != null && panel.IsBuilt) {
			panel.FindElement("greeting").Text = name.Length == 0 ? "Type a name" : "Hello, " + name + "!";
		}
	}

	static string Percent(float fraction) {
		return (fraction * 100f).ToString("0.###", CultureInfo.InvariantCulture) + "%";
	}
}
