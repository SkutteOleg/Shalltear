#include "TiltTable.h"

SLT_REGISTER_TYPE(TiltTable)
SLT_REGISTER_TYPE(TiltBall)

namespace {

constexpr f32 HALF_WIDTH = 4.0f;
constexpr f32 HALF_DEPTH = 6.0f;
constexpr f32 WALL = 0.5f;
// a drag over 1/5 of the screen = full tilt
constexpr f32 DRAG_FOR_FULL_TILT = 0.2f;

} // namespace

void TiltTable::OnEnable() {
	// accelerometer on only while enabled (battery)
	MotionSensors::SetEnabled(true);
	_bumps = 0;
}

void TiltTable::OnDisable() {
	MotionSensors::SetEnabled(false);
}

// OnEnable can't make objects -> table built on 1st update
void TiltTable::OnUpdate() {
	if (!_ball.IsValid()) {
		Build();
	}
}

void TiltTable::Build() {
	// floor + 4 walls (colliders without Rigidbody are static)
	AddBox("Floor", {0.0f, -WALL, 0.0f}, {HALF_WIDTH * 2.0f, WALL, HALF_DEPTH * 2.0f});
	AddBox("Left Wall", {-HALF_WIDTH - WALL * 0.5f, 0.5f, 0.0f}, {WALL, 1.0f, HALF_DEPTH * 2.0f + WALL * 2.0f});
	AddBox("Right Wall", {HALF_WIDTH + WALL * 0.5f, 0.5f, 0.0f}, {WALL, 1.0f, HALF_DEPTH * 2.0f + WALL * 2.0f});
	AddBox("Near Wall", {0.0f, 0.5f, -HALF_DEPTH - WALL * 0.5f}, {HALF_WIDTH * 2.0f, 1.0f, WALL});
	AddBox("Far Wall", {0.0f, 0.5f, HALF_DEPTH + WALL * 0.5f}, {HALF_WIDTH * 2.0f, 1.0f, WALL});

	_ball = SceneSystem::CreateObject("Ball", GetOwner()->GetScene());
	SceneObject *ball = _ball.Get();
	ball->SetLocalPosition({0.0f, 0.5f, 0.0f});
	MeshRenderer *renderer = ball->AddComponent<MeshRenderer>().Get();
	renderer->SetMesh(ballMesh);
	renderer->SetMaterial(0, ballMaterial);
	ball->AddComponent<SphereCollider>()->SetRadius(0.5f);
	// tilt = only pull (gravity off)
	ball->AddComponent<Rigidbody>()->SetUseGravity(false);
	ball->AddComponent<AudioSource>();
	ball->AddComponent<TiltBall>()->table = Handle<TiltTable>(this);
}

void TiltTable::AddBox(std::string_view name, Vec3 position, Vec3 size) {
	SceneObject *object = SceneSystem::CreateObject(name, GetOwner()->GetScene()).Get();
	object->SetLocalPosition(position);
	// 1 m cube (mesh + collider sized by scale)
	object->SetLocalScale(size);
	MeshRenderer *renderer = object->AddComponent<MeshRenderer>().Get();
	renderer->SetMesh(boxMesh);
	renderer->SetMaterial(0, tableMaterial);
	object->AddComponent<BoxCollider>();
}

Vec2 TiltTable::ReadTilt() {
	if (MotionSensors::HasAccelerometer()) {
		// flat on a table, gravity is along -z (x/y tilt)
		const Vec3 pull = MotionSensors::GetAcceleration();
		return {-pull.x / 9.81f, -pull.y / 9.81f};
	}
	// no accelerometer (a desktop) -> table tilted by drag
	const bool down = !Input::GetTouches().empty() || Input::IsMouseButtonDown(MouseButton::Left);
	const Vec2I at = Input::GetTouches().empty() ? Input::GetMousePosition() : Input::GetTouches()[0].positionPx;
	if (!down) {
		_dragging = false;
		return {};
	}
	if (!_dragging) {
		_dragging = true;
		_dragStart = at;
	}
	const f32 reach = static_cast<f32>(std::max(std::min(Screen::GetWidth(), Screen::GetHeight()), 1)) * DRAG_FOR_FULL_TILT;
	const Vec2 tilt{static_cast<f32>(at.x - _dragStart.x) / reach, static_cast<f32>(_dragStart.y - at.y) / reach};
	return tilt.Length() > 1.0f ? tilt.Normalized() : tilt;
}

void TiltTable::OnFixedUpdate() {
	SceneObject *ball = _ball.Get();
	Rigidbody *body = ball ? ball->GetComponent<Rigidbody>().Get() : nullptr;
	if (!body) {
		return;
	}
	const Vec2 tilt = ReadTilt();
	Vec3 velocity = body->GetLinearVelocity();
	velocity.x += tilt.x * acceleration * Time::GetFixedDeltaTime();
	velocity.z += tilt.y * acceleration * Time::GetFixedDeltaTime();
	// ball should roll on table, never hop off
	velocity.y = 0.0f;
	body->SetLinearVelocity(velocity);
}

void TiltBall::OnCollisionEnter(const Collision &collision) {
	TiltTable *owner = table.Get();
	SceneObject *other = collision.object.Get();
	if (!owner || !other || other->name == "Floor") {
		return;
	}
	owner->CountBump();
	// short, soft buzz (long = error)
	Haptics::Vibrate(0.03f, 0.6f);
	if (AudioSource *audio = GetOwner()->GetComponent<AudioSource>().Get()) {
		audio->PlayOneShot(owner->bumpSound.Get());
	}
}
