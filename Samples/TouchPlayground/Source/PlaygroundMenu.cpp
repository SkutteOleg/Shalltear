#include "PlaygroundMenu.h"

SLT_REGISTER_TYPE(PlaygroundMenu)

namespace {

// button tap -> menu replaced by its scene
void Wire(UIPanelRenderer &menu, std::string_view id, Handle<SceneAsset> scene) {
	menu.GetContext()->Events(menu.FindElement(id)).onClick = [scene] {
		if (SceneAsset *asset = scene.Get()) {
			SceneSystem::ReplaceScenes(asset->assetId);
		}
	};
}

} // namespace

void PlaygroundMenu::OnEnable() {
	UIPanelRenderer *menu = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (!menu || !menu->GetContext()) {
		SLT_LOG_WARN("TouchPlayground", "PlaygroundMenu needs a UIPanelRenderer above it on the same object");
		return;
	}
	Wire(*menu, "paint", paintScene);
	Wire(*menu, "tilt", tiltScene);
	Wire(*menu, "name", nameScene);
	Wire(*menu, "status", statusScene);
}

void PlaygroundMenu::OnDisable() {
	UIPanelRenderer *menu = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (!menu || !menu->GetContext()) {
		return;
	}
	for (std::string_view id : {"paint", "tilt", "name", "status"}) {
		menu->GetContext()->Events(menu->FindElement(id)).onClick = nullptr;
	}
}
