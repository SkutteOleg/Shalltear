using Shalltear;

public sealed class IslandPlayer : Behavior {
	public float speed = 8f;

	readonly InputActionMap _controls = new();
	readonly ActionId _move;

	public IslandPlayer() {
		_move = _controls.RegisterAction("Move", ActionType.Axis2D);
		_controls.Bind(_move, InputBinding.Key(Key.D, 1f, 0));
		_controls.Bind(_move, InputBinding.Key(Key.A, -1f, 0));
		_controls.Bind(_move, InputBinding.Key(Key.W, 1f, 1));
		_controls.Bind(_move, InputBinding.Key(Key.S, -1f, 1));
		_controls.Bind(_move, InputBinding.GamepadAxis(GamepadAxis.LeftX, 1f, 0));
		_controls.Bind(_move, InputBinding.GamepadAxis(GamepadAxis.LeftY, 1f, 1));
	}

	protected override void OnEnable() {
		_controls.Enable();
	}

	protected override void OnDisable() {
		_controls.Disable();
	}

	protected override void OnDestroy() {
		_controls.Dispose();
	}

	protected override void OnUpdate() {
		_controls.Evaluate();
		Vec2 input = _controls.GetAxis2D(_move);
		if (input.Length > 1f) {
			input = input.Normalized;
		}

		CharacterController? body = Owner.GetComponent<CharacterController>();
		if (body == null) {
			return;
		}
		body.SimpleMove(new Vec3(input.x * speed, 0f, input.y * speed));
	}
}
