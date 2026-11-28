using System;

using Shalltear;

// walled table + a ball rolled by phone tilt
public sealed class TiltTable : Behavior {
	// set in scene (only assets referenced by scenes get cooked)
	public Mesh? ballMesh;
	public Mesh? boxMesh;
	public Material? ballMaterial;
	public Material? tableMaterial;
	public AudioClip? bumpSound;
	// speed gained per second at full tilt
	public float acceleration = 12f;

	const float HALF_WIDTH = 4f;
	const float HALF_DEPTH = 6f;
	const float WALL = 0.5f;
	// a drag over 1/5 of the screen = full tilt
	const float DRAG_FOR_FULL_TILT = 0.2f;

	SceneObject? _ball;
	Vec2I _dragStart;
	bool _dragging;

	public SceneObject? Ball => _ball;
	public int Bumps { get; private set; }

	internal void CountBump() {
		++Bumps;
	}

	protected override void OnEnable() {
		// accelerometer on only while enabled (battery)
		MotionSensors.SetEnabled(true);
		Bumps = 0;
	}

	protected override void OnDisable() {
		MotionSensors.SetEnabled(false);
	}

	// OnEnable can't make objects -> table built on 1st update
	protected override void OnUpdate() {
		if (_ball == null) {
			Build();
		}
	}

	void Build() {
		// floor + 4 walls (colliders without Rigidbody are static)
		AddBox("Floor", new Vec3(0f, -WALL, 0f), new Vec3(HALF_WIDTH * 2f, WALL, HALF_DEPTH * 2f));
		AddBox("Left Wall", new Vec3(-HALF_WIDTH - WALL * 0.5f, 0.5f, 0f), new Vec3(WALL, 1f, HALF_DEPTH * 2f + WALL * 2f));
		AddBox("Right Wall", new Vec3(HALF_WIDTH + WALL * 0.5f, 0.5f, 0f), new Vec3(WALL, 1f, HALF_DEPTH * 2f + WALL * 2f));
		AddBox("Near Wall", new Vec3(0f, 0.5f, -HALF_DEPTH - WALL * 0.5f), new Vec3(HALF_WIDTH * 2f, 1f, WALL));
		AddBox("Far Wall", new Vec3(0f, 0.5f, HALF_DEPTH + WALL * 0.5f), new Vec3(HALF_WIDTH * 2f, 1f, WALL));

		SceneObject ball = SceneSystem.CreateObject("Ball", null, Scene);
		ball.LocalPosition = new Vec3(0f, 0.5f, 0f);
		MeshRenderer renderer = ball.AddComponent<MeshRenderer>();
		renderer.Mesh = ballMesh;
		renderer.SetMaterial(0, ballMaterial);
		ball.AddComponent<SphereCollider>().Radius = 0.5f;
		// tilt = only pull (gravity off)
		ball.AddComponent<Rigidbody>().UseGravity = false;
		ball.AddComponent<AudioSource>();
		ball.AddComponent<TiltBall>().table = this;
		_ball = ball;
	}

	void AddBox(string name, Vec3 position, Vec3 size) {
		SceneObject box = SceneSystem.CreateObject(name, null, Scene);
		box.LocalPosition = position;
		// 1 m cube (mesh + collider sized by scale)
		box.LocalScale = size;
		MeshRenderer renderer = box.AddComponent<MeshRenderer>();
		renderer.Mesh = boxMesh;
		renderer.SetMaterial(0, tableMaterial);
		box.AddComponent<BoxCollider>();
	}

	Vec2 ReadTilt() {
		if (MotionSensors.HasAccelerometer) {
			// flat on a table, gravity is along -z (x/y tilt)
			Vec3 pull = MotionSensors.Acceleration;
			return new Vec2(-pull.x / 9.81f, -pull.y / 9.81f);
		}
		// no accelerometer (a desktop) -> table tilted by drag
		Span<Touch> touches = stackalloc Touch[1];
		bool touched = Input.GetTouches(touches) > 0;
		bool down = touched || Input.IsMouseButtonDown(MouseButton.Left);
		Vec2I at = touched ? touches[0].positionPx : Input.MousePosition;
		if (!down) {
			_dragging = false;
			return default;
		}
		if (!_dragging) {
			_dragging = true;
			_dragStart = at;
		}
		float reach = Math.Max(Math.Min(Screen.Width, Screen.Height), 1) * DRAG_FOR_FULL_TILT;
		Vec2 tilt = new((at.x - _dragStart.x) / reach, (_dragStart.y - at.y) / reach);
		return tilt.Length > 1f ? tilt.Normalized : tilt;
	}

	protected override void OnFixedUpdate() {
		Rigidbody? body = _ball == null ? null : _ball.GetComponent<Rigidbody>();
		if (body == null) {
			return;
		}
		Vec2 tilt = ReadTilt();
		Vec3 velocity = body.LinearVelocity;
		velocity.x += tilt.x * acceleration * Time.FixedDeltaTime;
		velocity.z += tilt.y * acceleration * Time.FixedDeltaTime;
		// ball should roll on table, never hop off
		velocity.y = 0f;
		body.LinearVelocity = velocity;
	}
}
