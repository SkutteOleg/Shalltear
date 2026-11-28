#pragma once

#include "Shalltear.h"

// "back" button of a scene's panel + Android's back gesture
class BackToMenu : public Behavior {
public:
	SLT_REFLECT_COMPONENT(BackToMenu, Behavior)
	SLT_REFLECT_FIELD(menuScene)
	SLT_END_REFLECT()

	Handle<SceneAsset> menuScene;

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnUpdate() override;

private:
	void GoBack() const;
};
