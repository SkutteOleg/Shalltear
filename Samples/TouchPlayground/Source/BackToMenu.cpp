#include "BackToMenu.h"

SLT_REGISTER_TYPE(BackToMenu)

void BackToMenu::OnEnable() {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (!panel || !panel->GetContext()) {
		return;
	}
	Handle<BackToMenu> self(this);
	panel->GetContext()->Events(panel->FindElement("back")).onClick = [self] {
		if (const BackToMenu *back = self.Get()) {
			back->GoBack();
		}
	};
}

void BackToMenu::OnDisable() {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (panel && panel->GetContext()) {
		panel->GetContext()->Events(panel->FindElement("back")).onClick = nullptr;
	}
}

// Android's back gesture = Escape key
void BackToMenu::OnUpdate() {
	if (Input::WasKeyPressed(Key::Escape)) {
		GoBack();
	}
}

void BackToMenu::GoBack() const {
	if (SceneAsset *menu = menuScene.Get()) {
		SceneSystem::ReplaceScenes(menu->assetId);
	}
}
