using Shalltear;

// "back" button of a scene's panel + Android's back gesture
public sealed class BackToMenu : Behavior {
	public SceneAsset? menuScene;

	protected override void OnEnable() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel == null || !panel.IsBuilt) {
			return;
		}
		panel.FindElement("back").SetHandler(UIEvent.Click, click => GoBack());
	}

	protected override void OnDisable() {
		UIPanelRenderer? panel = Owner.GetComponent<UIPanelRenderer>();
		if (panel != null && panel.IsBuilt) {
			panel.FindElement("back").SetHandler(UIEvent.Click, null);
		}
	}

	// Android's back gesture = Escape key
	protected override void OnUpdate() {
		if (Input.WasKeyPressed(Key.Escape)) {
			GoBack();
		}
	}

	void GoBack() {
		if (menuScene != null) {
			SceneSystem.ReplaceScenes(menuScene);
		}
	}
}
