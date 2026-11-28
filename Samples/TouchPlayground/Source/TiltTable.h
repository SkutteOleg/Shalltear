#pragma once

#include "Shalltear.h"

// walled table + a ball rolled by phone tilt
class TiltTable : public Behavior {
public:
	SLT_REFLECT_COMPONENT(TiltTable, Behavior)
	SLT_REFLECT_FIELD(ballMesh)
	SLT_REFLECT_FIELD(boxMesh)
	SLT_REFLECT_FIELD(ballMaterial)
	SLT_REFLECT_FIELD(tableMaterial)
	SLT_REFLECT_FIELD(bumpSound)
	SLT_REFLECT_FIELD(acceleration)
	SLT_END_REFLECT()

	// set in scene (only assets referenced by scenes get cooked)
	Handle<MeshAsset> ballMesh;
	Handle<MeshAsset> boxMesh;
	Handle<MaterialAsset> ballMaterial;
	Handle<MaterialAsset> tableMaterial;
	Handle<AudioClip> bumpSound;
	// speed gained per second at full tilt
	f32 acceleration = 12.0f;

	Handle<SceneObject> GetBall() const { return _ball; }
	u32 GetBumps() const { return _bumps; }
	void CountBump() { ++_bumps; }

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnUpdate() override;
	void OnFixedUpdate() override;

private:
	void Build();
	void AddBox(std::string_view name, Vec3 position, Vec3 size);
	Vec2 ReadTilt();

	Handle<SceneObject> _ball;
	Vec2I _dragStart;
	bool _dragging = false;
	u32 _bumps = 0;
};

// on the ball (wall hit -> buzz + bump sound)
class TiltBall : public Behavior, public PhysicsListener {
public:
	SLT_REFLECT_COMPONENT(TiltBall, Behavior)
	SLT_END_REFLECT()

	Handle<TiltTable> table;

protected:
	void OnCollisionEnter(const Collision &collision) override;
};
