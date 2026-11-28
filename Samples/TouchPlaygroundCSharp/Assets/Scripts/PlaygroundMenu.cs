using Shalltear;

// menu = a button per scene, found by id in Menu.slxml
public sealed class PlaygroundMenu : Behavior {
	public SceneAsset? paintScene;
	public SceneAsset? tiltScene;
	public SceneAsset? nameScene;
	public SceneAsset? statusScene;

	static readonly string[] _buttons = { "paint", "tilt", "name", "status" };

	protected override void OnEnable() {
		UIPanelRenderer? menu = Owner.GetComponent<UIPanelRenderer>();
		if (menu == null || !menu.IsBuilt) {
			Log.Warn("TouchPlayground", "PlaygroundMenu needs a UIPanelRenderer above it on the same object");
			return;
		}
		Wire(menu, "paint", paintScene);
		Wire(menu, "tilt", tiltScene);
		Wire(menu, "name", nameScene);
		Wire(menu, "status", statusScene);
	}

	protected override void OnDisable() {
		UIPanelRenderer? menu = Owner.GetComponent<UIPanelRenderer>();
		if (menu == null || !menu.IsBuilt) {
			return;
		}
		foreach (string id in _buttons) {
			menu.FindElement(id).SetHandler(UIEvent.Click, null);
		}
	}

	// button tap -> menu replaced by its scene
	static void Wire(UIPanelRenderer menu, string id, SceneAsset? scene) {
		menu.FindElement(id).SetHandler(UIEvent.Click, click => {
			if (scene != null) {
				SceneSystem.ReplaceScenes(scene);
			}
		});
	}
}
