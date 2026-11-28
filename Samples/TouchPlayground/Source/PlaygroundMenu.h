#pragma once

#include "Shalltear.h"

// menu = a button per scene, found by id in Menu.slxml
class PlaygroundMenu : public Behavior {
public:
	SLT_REFLECT_COMPONENT(PlaygroundMenu, Behavior)
	SLT_REFLECT_FIELD(paintScene)
	SLT_REFLECT_FIELD(tiltScene)
	SLT_REFLECT_FIELD(nameScene)
	SLT_REFLECT_FIELD(statusScene)
	SLT_END_REFLECT()

	Handle<SceneAsset> paintScene;
	Handle<SceneAsset> tiltScene;
	Handle<SceneAsset> nameScene;
	Handle<SceneAsset> statusScene;

protected:
	void OnEnable() override;
	void OnDisable() override;
};
