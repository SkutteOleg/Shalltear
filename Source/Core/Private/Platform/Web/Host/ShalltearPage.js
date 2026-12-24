if (ENVIRONMENT_IS_WEB) {
	(() => {
		"use strict";

		// must match WebBridge.h
		const RING_VERSION = 1;
		const RECORD_BYTES = 64;
		const HEADER_BYTES = 16;
		const RECORD_VALUES = 6;
		const WRITTEN = 0;
		const READ = 1;
		const DROPPED = 2;
		const KIND_VISIBILITY = 1;
		const KIND_FOCUS = 2;
		const KIND_POINTER_MOVE = 3;
		const KIND_SIZE = 4;
		const KIND_REFRESH = 5;
		const KIND_FULLSCREEN = 6;
		const KIND_POINTER_LOCK = 7;
		const KIND_INSETS = 8;
		const KIND_REFUSED = 9;
		const KIND_KEY = 10;
		const KIND_POINTER_BUTTON = 11;
		const KIND_WHEEL = 12;
		const KIND_POINTER_LEAVE = 13;
		const KIND_TEXT_STATE = 14;
		const KIND_TEXT_SUBMIT = 15;
		const FLAG_DOWN = 1;
		const FLAG_REPEAT = 2;
		const FLAG_BUTTONS = 4;
		// PointerEvent.buttons bit for each DOM MouseEvent.button (0..4)
		const MOUSE_BUTTON_BITS = [1, 4, 2, 8, 16];
		const POINTER_MOUSE = 0;
		const POINTER_TOUCH = 1;
		const POINTER_PEN = 2;
		const ACTION_DOWN = 1;
		const ACTION_UP = 2;
		const ACTION_CANCEL = 3;
		const CODE_WORDS = 5;
		const PAD_SLOTS = 4;
		const PAD_BUTTONS = 17;
		const PAD_AXES = 4;
		const PAD_BYTES = 8 + 4 * (PAD_BUTTONS + PAD_AXES);
		const PAD_LEFT_TRIGGER = 6;
		const PAD_RIGHT_TRIGGER = 7;
		// must match TextInputKind
		const INPUT_MODES = ["text", "numeric", "decimal", "email", "url", "text"];
		const TEXT_PASSWORD = 5;
		const CAUSE_VISIBILITY_CHANGE = 0;
		const CAUSE_PAGE_TRANSITION = 1;
		const ENTER_FULLSCREEN = 1;
		const EXIT_FULLSCREEN = 2;
		const LOCK_POINTER = 3;
		const UNLOCK_POINTER = 4;
		const WRITE_CLIPBOARD = 5;
		const OPEN_URL = 6;
		// must match WebServices.cpp's PageAPI
		const API_VIBRATE = 1;
		const API_ACCELEROMETER = 2;
		const API_GYROSCOPE = 3;
		const API_WAKE_LOCK = 4;
		// must match WebWindow.cpp + Web.cmake's hand-over
		const CANVAS = "#canvas";
		// must match SystemCursor's order
		const CURSORS = ["default", "text", "crosshair", "pointer", "ew-resize", "ns-resize", "nwse-resize", "nesw-resize", "move", "not-allowed"];
		const PASTE_MS = 2000;
		const RADIANS_PER_DEGREE = Math.PI / 180;

		const REFRESH_FRAMES = 30;
		const COMMON_RATES = [24, 25, 30, 48, 50, 60, 72, 75, 85, 90, 100, 120, 144, 160, 165, 170, 175, 180, 200, 240, 280, 360, 480, 500];
		const BACKLOG_RETRY_MS = 10;
		const LOG_BATCH_MS = 50;
		const LOG_BATCH_LINES = 100;
		const LOG_LEVELS = ["trace", "debug", "info", "warn", "error", "fatal"];
		const USER_DATA = "/user";

		const query = new URLSearchParams(location.search);
		const backlog = [];
		const lines = [];
		let ring = null;
		let retry = 0;
		let lineTimer = 0;
		let sending = Promise.resolve();
		let forwarding = false;
		let stopped = false;
		let visible = true;
		let focused = false;
		let userData = null;
		let persistAsked = false;
		let writtenBack = 0;
		let canvas = null;
		let posted = null;
		let measuring = 0;
		const pending = new Map();
		let lockWanted = false;
		let openDialogs = 0;
		let pasted = null;
		let wake = null;
		let wakeWanted = false;
		let motion = null;
		const motionSeen = { acceleration: false, rotation: false };
		let insetProbe = null;
		let postedInsets = null;
		let padSlots = 0;
		let textField = null;
		let textLine = null;
		let textArea = null;
		let textCount = 0;
		let composingFrom = -1;
		const keysDown = new Set();
		const mouseButtonsDown = new Set();
		let lockClick = null;
		let audioContext = null;
		let audioWanted = false;

		function now(event) {
			return performance.timeOrigin + (event ? event.timeStamp : performance.now());
		}

		function counters() {
			return new Int32Array(wasmMemory.buffer, ring.address, 4);
		}

		function write(record) {
			const shared = counters();
			const written = Atomics.load(shared, WRITTEN) >>> 0;
			if (((written - (Atomics.load(shared, READ) >>> 0)) >>> 0) >= ring.capacity) {
				return false;
			}
			const slot = ring.address + HEADER_BYTES + (written % ring.capacity) * RECORD_BYTES;
			const words = new Int32Array(wasmMemory.buffer, slot, 2 + RECORD_VALUES);
			const axes = new Float32Array(wasmMemory.buffer, slot + 4 * (2 + RECORD_VALUES), RECORD_VALUES);
			words[0] = record.kind;
			words[1] = record.flags ?? 0;
			for (let i = 0; i < RECORD_VALUES; ++i) {
				words[2 + i] = record.values?.[i] ?? 0;
				axes[i] = record.axes?.[i] ?? 0;
			}
			new Float64Array(wasmMemory.buffer, slot + RECORD_BYTES - 8, 1)[0] = record.time;
			Atomics.store(shared, WRITTEN, (written + 1) | 0);
			Atomics.notify(shared, WRITTEN);
			return true;
		}

		function writeBacklog() {
			retry = 0;
			while (backlog.length > 0 && !stopped && write(backlog[0])) {
				backlog.shift();
			}
			if (backlog.length > 0 && !stopped) {
				retry = setTimeout(writeBacklog, BACKLOG_RETRY_MS);
			}
		}

		// full ring: records queued in order, adjacent pointer moves merged
		function post(record) {
			if (stopped || !ring) {
				return;
			}
			record.time ??= now();
			if (backlog.length === 0 && write(record)) {
				return;
			}
			const last = backlog.length - 1;
			const merged = last >= 0 ? backlog[last] : null;
			if (record.kind === KIND_POINTER_MOVE && merged?.kind === KIND_POINTER_MOVE && merged.values?.[2] === record.values?.[2]) {
				// replaced move's movement carried over (only movement read under pointer lock)
				record.axes = [record.axes?.[0] ?? 0, (record.axes?.[1] ?? 0) + (merged.axes?.[1] ?? 0), (record.axes?.[2] ?? 0) + (merged.axes?.[2] ?? 0)];
				backlog[last] = record;
				Atomics.add(counters(), DROPPED, 1);
			} else {
				backlog.push(record);
			}
			retry ||= setTimeout(writeBacklog, BACKLOG_RETRY_MS);
		}

		function setVisible(shown, cause, event) {
			if (shown !== visible) {
				visible = shown;
				if (!shown) {
					keysDown.clear();
					mouseButtonsDown.clear();
				}
				post({ kind: KIND_VISIBILITY, values: [shown ? 1 : 0, cause], time: now(event) });
			}
		}

		function setFocus(has, event) {
			if (has !== focused) {
				focused = has;
				post({ kind: KIND_FOCUS, values: [has ? 1 : 0], time: now(event) });
			}
		}

		function slotOf(kind) {
			if (kind === ENTER_FULLSCREEN || kind === EXIT_FULLSCREEN) {
				return "fullscreen";
			}
			if (kind === LOCK_POINTER || kind === UNLOCK_POINTER) {
				return "lock";
			}
			return kind === WRITE_CLIPBOARD ? "clipboard" : "open";
		}

		function lockPointer() {
			if (!canvas?.requestPointerLock) {
				return false;
			}
			if (document.pointerLockElement === canvas) {
				return true;
			}
			if (openDialogs > 0) {
				return false;
			}
			const ask = (options) => {
				try {
					return Promise.resolve(canvas.requestPointerLock(options));
				} catch (error) {
					return Promise.reject(error);
				}
			};
			// raw movement where offered, else a plain lock
			return ask({ unadjustedMovement: true }).then(() => true, (error) => {
				if (error?.name !== "NotSupportedError") {
					return false;
				}
				return ask().then(() => true, () => false);
			});
		}

		function attempt(request) {
			switch (request.kind) {
			case ENTER_FULLSCREEN: {
				const container = canvas?.parentElement;
				if (!container?.requestFullscreen) {
					return true;
				}
				if (document.fullscreenElement?.contains(canvas)) {
					return true;
				}
				return container.requestFullscreen().then(() => true, () => false);
			}
			case EXIT_FULLSCREEN:
				if (!document.fullscreenElement) {
					return true;
				}
				return document.exitFullscreen().then(() => true, () => true);
			case LOCK_POINTER:
				return lockPointer();
			case UNLOCK_POINTER:
				if (document.pointerLockElement === canvas) {
					document.exitPointerLock();
				}
				return true;
			case WRITE_CLIPBOARD:
				if (!navigator.clipboard?.writeText) {
					return true;
				}
				return navigator.clipboard.writeText(request.text).then(() => true, () => false);
			case OPEN_URL: {
				const opened = window.open(request.text, "_blank");
				if (opened) {
					opened.opener = null;
				}
				return opened !== null;
			}
			}
			return true;
		}

		function refuse(request) {
			if (stopped) {
				return;
			}
			pending.set(slotOf(request.kind), request);
			post({ kind: KIND_REFUSED, values: [request.kind] });
		}

		function perform(request) {
			pending.delete(slotOf(request.kind));
			let result = false;
			try {
				result = attempt(request);
			} catch {
				result = false;
			}
			Promise.resolve(result).then((done) => !done && refuse(request), () => refuse(request));
		}

		function request(kind, text) {
			if (stopped) {
				return 0;
			}
			if (kind === LOCK_POINTER || kind === UNLOCK_POINTER) {
				lockWanted = kind === LOCK_POINTER;
			}
			perform({ kind, text });
			return kind === WRITE_CLIPBOARD && !navigator.clipboard?.writeText ? 0 : 1;
		}

		// refused requests retried inside next key press/click
		function performPending(event) {
			if (event?.type === "pointerdown" && event.target === canvas && pointerType(event) === POINTER_MOUSE && pending.has("lock")) {
				lockClick = event;
			}
			for (const waiting of [...pending.values()]) {
				perform(waiting);
			}
			resumeAudio();
		}

		// audio context allowed to start only inside a user's action
		function resumeAudio() {
			if (audioContext && audioWanted && audioContext.state !== "closed") {
				audioContext.resume().catch(() => {});
			}
		}

		function setAudio(context, wanted) {
			audioContext = context;
			audioWanted = wanted;
			if (wanted) {
				resumeAudio();
			} else if (context.state !== "closed") {
				context.suspend().catch(() => {});
			}
		}

		function setCursor(index) {
			if (canvas) {
				canvas.style.cursor = CURSORS[index] ?? "none";
			}
		}

		function pastedText() {
			return pasted && performance.now() - pasted.time <= PASTE_MS ? pasted.text : null;
		}

		function readClipboard() {
			return navigator.clipboard?.readText?.() ?? null;
		}

		function acquireWake() {
			if (!wakeWanted || wake || document.visibilityState !== "visible" || !navigator.wakeLock?.request) {
				return;
			}
			navigator.wakeLock.request("screen").then((sentinel) => {
				if (!wakeWanted) {
					sentinel.release().catch(() => {});
					return;
				}
				wake = sentinel;
				sentinel.addEventListener("release", () => {
					if (wake === sentinel) {
						wake = null;
					}
				});
			}, () => {});
		}

		function keepAwake(on) {
			wakeWanted = on;
			if (on) {
				acquireWake();
			} else if (wake) {
				wake.release().catch(() => {});
				wake = null;
			}
		}

		function hasAPI(kind) {
			switch (kind) {
			case API_VIBRATE:
				return typeof navigator.vibrate === "function";
			case API_ACCELEROMETER:
				return typeof DeviceMotionEvent !== "undefined" && motionSeen.acceleration;
			case API_GYROSCOPE:
				return typeof DeviceMotionEvent !== "undefined" && motionSeen.rotation;
			case API_WAKE_LOCK:
				return typeof navigator.wakeLock?.request === "function";
			}
			return false;
		}

		function vibrate(milliseconds) {
			if (typeof navigator.vibrate === "function") {
				navigator.vibrate(milliseconds);
			}
		}

		function noteMotion(event) {
			motionSeen.acceleration ||= event.accelerationIncludingGravity?.x != null;
			motionSeen.rotation ||= event.rotationRate?.alpha != null;
		}

		// slots: a sequence word (odd while written), then 6 floats
		function sensors(on, slots) {
			if (motion) {
				window.removeEventListener("devicemotion", motion);
				motion = null;
			}
			if (!on || typeof DeviceMotionEvent === "undefined") {
				return;
			}
			motion = (event) => {
				const gravity = event.accelerationIncludingGravity;
				const rate = event.rotationRate;
				const sequence = new Int32Array(wasmMemory.buffer, slots, 1);
				const values = new Float32Array(wasmMemory.buffer, slots + 4, 6);
				Atomics.add(sequence, 0, 1);
				values[0] = gravity?.x ?? 0;
				values[1] = gravity?.y ?? 0;
				values[2] = gravity?.z ?? 0;
				values[3] = (rate?.beta ?? 0) * RADIANS_PER_DEGREE;
				values[4] = (rate?.gamma ?? 0) * RADIANS_PER_DEGREE;
				values[5] = (rate?.alpha ?? 0) * RADIANS_PER_DEGREE;
				Atomics.add(sequence, 0, 1);
			};
			window.addEventListener("devicemotion", motion);
		}

		function measureInsets() {
			if (!canvas) {
				return;
			}
			if (!insetProbe) {
				insetProbe = document.createElement("div");
				insetProbe.style.cssText = "position: fixed; visibility: hidden; pointer-events: none; " +
					"padding: env(safe-area-inset-top) env(safe-area-inset-right) env(safe-area-inset-bottom) env(safe-area-inset-left)";
				document.body.appendChild(insetProbe);
			}
			const style = getComputedStyle(insetProbe);
			const rect = canvas.getBoundingClientRect();
			const ratio = window.devicePixelRatio || 1;
			const inset = (safe, offset) => Math.round(Math.max(0, (parseFloat(safe) || 0) - offset) * ratio);
			const values = [inset(style.paddingLeft, rect.left), inset(style.paddingTop, rect.top),
				inset(style.paddingRight, window.innerWidth - rect.right), inset(style.paddingBottom, window.innerHeight - rect.bottom)];
			if (!postedInsets || values.some((value, index) => value !== postedInsets[index])) {
				postedInsets = values;
				post({ kind: KIND_INSETS, values });
			}
		}

		function packCode(code) {
			const words = new Array(CODE_WORDS).fill(0);
			for (let i = 0; i < Math.min(code.length, CODE_WORDS * 4); ++i) {
				words[i >> 2] |= (code.charCodeAt(i) & 0x7f) << ((i & 3) * 8);
			}
			return words;
		}

		function acceptsKeys(event) {
			const target = event.target;
			return target === canvas || target === document.body || target === document.documentElement || target === window;
		}

		function postKey(event) {
			const characters = [...event.key];
			const produced = characters.length === 1 ? characters[0].codePointAt(0) : 0;
			const down = event.type === "keydown";
			if (down) {
				keysDown.add(event.code);
			} else {
				keysDown.delete(event.code);
			}
			post({
				kind: KIND_KEY, flags: (down ? FLAG_DOWN : 0) | (event.repeat ? FLAG_REPEAT : 0),
				values: [...packCode(event.code), produced], time: now(event),
			});
		}

		function onKey(event) {
			// key release without a posted press dropped
			if (!acceptsKeys(event) || (event.type === "keyup" && !keysDown.has(event.code))) {
				return;
			}
			postKey(event);
			// clipboard shortcuts left to browser (copy/paste events should follow)
			const clipboard = (event.ctrlKey || event.metaKey) && ["c", "v", "x"].includes(event.key.toLowerCase());
			if (!clipboard) {
				event.preventDefault();
			}
		}

		function pointerType(event) {
			return event.pointerType === "touch" ? POINTER_TOUCH : event.pointerType === "pen" ? POINTER_PEN : POINTER_MOUSE;
		}

		// in canvas's device px
		function position(event) {
			const rect = canvas.getBoundingClientRect();
			const width = posted?.[0] ?? rect.width;
			const height = posted?.[1] ?? rect.height;
			const x = rect.width > 0 ? ((event.clientX - rect.left) * width) / rect.width : 0;
			const y = rect.height > 0 ? ((event.clientY - rect.top) * height) / rect.height : 0;
			return [Math.floor(x), Math.floor(y)];
		}

		function postMouseButton(event, pointerId, button, action) {
			const [x, y] = position(event);
			post({
				kind: KIND_POINTER_BUTTON, values: [x, y, pointerId, POINTER_MOUSE, button, action],
				axes: [event.pressure ?? 0], time: now(event),
			});
		}

		function releaseMouseButtons(event, pointerId, buttonsMask = 0) {
			for (const button of [...mouseButtonsDown]) {
				const bit = MOUSE_BUTTON_BITS[button];
				if (bit && (buttonsMask & bit) !== 0) {
					continue;
				}
				mouseButtonsDown.delete(button);
				postMouseButton(event, pointerId, button, ACTION_UP);
			}
		}

		function syncMouseButtons(event, pointerId, buttonsMask, allowPress) {
			// chorded pointer events report extra presses/releases via buttons bitmask
			for (let button = 0; button < MOUSE_BUTTON_BITS.length; ++button) {
				const down = (buttonsMask & MOUSE_BUTTON_BITS[button]) !== 0;
				if (down && allowPress && !mouseButtonsDown.has(button)) {
					mouseButtonsDown.add(button);
					postMouseButton(event, pointerId, button, ACTION_DOWN);
				} else if (!down && mouseButtonsDown.has(button)) {
					mouseButtonsDown.delete(button);
					postMouseButton(event, pointerId, button, ACTION_UP);
				}
			}
		}

		function onPointerMove(event) {
			const ratio = window.devicePixelRatio || 1;
			const type = pointerType(event);
			const samples = event.getCoalescedEvents?.() ?? [];
			for (const sample of samples.length > 0 ? samples : [event]) {
				const buttons = sample.buttons ?? event.buttons ?? 0;
				if (type === POINTER_MOUSE) {
					const allowPress = mouseButtonsDown.size > 0 || document.pointerLockElement === canvas;
					syncMouseButtons(sample, event.pointerId, buttons, allowPress);
				}
				const [x, y] = position(sample);
				post({
					kind: KIND_POINTER_MOVE, flags: type === POINTER_MOUSE ? FLAG_BUTTONS : 0,
					values: [x, y, event.pointerId, type, buttons],
					axes: [sample.pressure, (sample.movementX ?? 0) * ratio, (sample.movementY ?? 0) * ratio], time: now(sample),
				});
			}
		}

		function onPointerButton(event) {
			const action = event.type === "pointerdown" ? ACTION_DOWN : event.type === "pointerup" ? ACTION_UP : ACTION_CANCEL;
			const type = pointerType(event);
			if (type === POINTER_MOUSE) {
				const reacquireLock = event === lockClick || (lockWanted && Boolean(canvas?.requestPointerLock) && document.pointerLockElement !== canvas);
				if (event === lockClick) {
					lockClick = null;
				}
				if (action === ACTION_DOWN) {
					(textField ?? canvas).focus({ preventScroll: true });
					if (reacquireLock) {
						return;
					}
					if (document.pointerLockElement !== canvas) {
						try {
							canvas.setPointerCapture(event.pointerId);
						} catch {
							// inactive pointer (a synthetic event's) can't be captured
						}
					}
					mouseButtonsDown.add(event.button);
					postMouseButton(event, event.pointerId, event.button, ACTION_DOWN);
					return;
				}
				if (action === ACTION_CANCEL) {
					releaseMouseButtons(event, event.pointerId, 0);
					return;
				}
				if (mouseButtonsDown.has(event.button)) {
					mouseButtonsDown.delete(event.button);
					postMouseButton(event, event.pointerId, event.button, ACTION_UP);
				}
				releaseMouseButtons(event, event.pointerId, event.buttons ?? 0);
				return;
			}
			if (action === ACTION_DOWN) {
				(textField ?? canvas).focus({ preventScroll: true });
				try {
					canvas.setPointerCapture(event.pointerId);
				} catch {
					// inactive pointer (a synthetic event's) can't be captured
				}
			}
			const [x, y] = position(event);
			post({
				kind: KIND_POINTER_BUTTON, values: [x, y, event.pointerId, type, event.button, action],
				axes: [event.pressure], time: now(event),
			});
		}

		function onWindowMouseUp(event) {
			if (mouseButtonsDown.size === 0) {
				return;
			}
			if (event.type === "pointerup" && pointerType(event) !== POINTER_MOUSE) {
				return;
			}
			const pointerId = event.pointerId ?? 0;
			if (mouseButtonsDown.has(event.button)) {
				mouseButtonsDown.delete(event.button);
				postMouseButton(event, pointerId, event.button, ACTION_UP);
			}
			releaseMouseButtons(event, pointerId, event.buttons ?? 0);
		}

		function onWheel(event) {
			const [x, y] = position(event);
			post({ kind: KIND_WHEEL, values: [x, y, event.deltaMode], axes: [event.deltaX, event.deltaY], time: now(event) });
			event.preventDefault();
		}

		function writePads() {
			const pads = navigator.getGamepads?.() ?? [];
			const sequence = new Int32Array(wasmMemory.buffer, padSlots, 1);
			Atomics.add(sequence, 0, 1);
			for (let index = 0; index < PAD_SLOTS; ++index) {
				const pad = pads[index];
				const base = padSlots + 4 + index * PAD_BYTES;
				const words = new Uint32Array(wasmMemory.buffer, base, 2);
				const values = new Float32Array(wasmMemory.buffer, base + 8, PAD_BUTTONS + PAD_AXES);
				words[0] = pad?.connected ? 1 : 0;
				words[1] = pad?.mapping === "standard" ? 1 : 0;
				for (let button = 0; button < PAD_BUTTONS; ++button) {
					const state = pad?.buttons[button];
					const analog = button === PAD_LEFT_TRIGGER || button === PAD_RIGHT_TRIGGER;
					values[button] = !state ? 0 : analog ? state.value : state.pressed ? 1 : 0;
				}
				for (let axis = 0; axis < PAD_AXES; ++axis) {
					values[PAD_BUTTONS + axis] = pad?.axes[axis] ?? 0;
				}
			}
			Atomics.add(sequence, 0, 1);
		}

		function watchPads() {
			if (!padSlots) {
				return;
			}
			const step = () => {
				if (stopped) {
					return;
				}
				writePads();
				requestAnimationFrame(step);
			};
			requestAnimationFrame(step);
		}

		function listenToCanvas() {
			if (!canvas.hasAttribute("tabindex")) {
				canvas.tabIndex = 0;
			}
			canvas.style.outline = "none";
			canvas.style.touchAction = "none";
			canvas.addEventListener("pointerdown", onPointerButton);
			canvas.addEventListener("pointerup", onPointerButton);
			canvas.addEventListener("pointercancel", onPointerButton);
			canvas.addEventListener("lostpointercapture", (event) => {
				if (pointerType(event) === POINTER_MOUSE && mouseButtonsDown.size > 0) {
					releaseMouseButtons(event, event.pointerId, event.buttons ?? 0);
				}
			});
			canvas.addEventListener("pointermove", onPointerMove);
			canvas.addEventListener("pointerleave", (event) => {
				if (pointerType(event) === POINTER_MOUSE) {
					post({ kind: KIND_POINTER_LEAVE, values: [0, 0, event.pointerId], time: now(event) });
				}
			});
			canvas.addEventListener("wheel", onWheel, { passive: false });
			canvas.addEventListener("contextmenu", (event) => event.preventDefault());
			// mousedown's default focus change would blur an open text field
			canvas.addEventListener("mousedown", (event) => textField && event.preventDefault());
		}

		function codePointsBefore(text, units) {
			let count = 0;
			for (let at = 0; at < units && at < text.length; ++count) {
				at += text.codePointAt(at) > 0xffff ? 2 : 1;
			}
			return count;
		}

		function unitsBefore(text, points) {
			let units = 0;
			for (let seen = 0; seen < points && units < text.length; ++seen) {
				units += text.codePointAt(units) > 0xffff ? 2 : 1;
			}
			return units;
		}

		function postText() {
			if (!textField || stopped || !ring) {
				return;
			}
			const text = textField.value;
			const [address, length] = Module["shalltearCopyText"](text);
			const start = textField.selectionStart ?? text.length;
			const end = textField.selectionEnd ?? text.length;
			const composing = composingFrom >= 0;
			post({
				kind: KIND_TEXT_STATE, flags: textCount,
				values: [address, length, codePointsBefore(text, start), codePointsBefore(text, end),
					composing ? codePointsBefore(text, composingFrom) : -1, composing ? codePointsBefore(text, end) : -1],
			});
		}

		function hiddenField(multiline) {
			const field = document.createElement(multiline ? "textarea" : "input");
			field.style.cssText = "position: fixed; left: 0; top: 0; width: 1px; height: 1px; opacity: 0; border: 0; padding: 0; pointer-events: none;";
			field.setAttribute("autocomplete", "off");
			field.setAttribute("autocapitalize", "off");
			field.spellcheck = false;
			field.addEventListener("input", postText);
			field.addEventListener("compositionstart", () => {
				composingFrom = field.selectionStart ?? 0;
				postText();
			});
			field.addEventListener("compositionupdate", postText);
			field.addEventListener("compositionend", () => {
				composingFrom = -1;
				postText();
			});
			field.addEventListener("selectionchange", postText);
			const onFieldKey = (event) => {
				const down = event.type === "keydown";
				if (down && event.key === "Enter" && !event.isComposing && !multiline) {
					post({ kind: KIND_TEXT_SUBMIT });
					event.preventDefault();
				} else if (!event.isComposing && (event.key === "Escape" || event.key === "Tab")) {
					postKey(event);
					event.preventDefault();
				} else if (!down && keysDown.has(event.code)) {
					postKey(event);
				}
			};
			field.addEventListener("keydown", onFieldKey);
			field.addEventListener("keyup", onFieldKey);
			document.body.appendChild(field);
			return field;
		}

		function beginText(kind, multiline, text, start, end, count) {
			const field = multiline ? (textArea ??= hiddenField(true)) : (textLine ??= hiddenField(false));
			if (textField && textField !== field) {
				textField.blur();
			}
			textField = field;
			textCount = count;
			composingFrom = -1;
			if (!multiline) {
				field.type = kind === TEXT_PASSWORD ? "password" : "text";
			}
			field.inputMode = INPUT_MODES[kind] ?? "text";
			field.value = text;
			field.setSelectionRange(unitsBefore(text, start), unitsBefore(text, end));
			field.focus({ preventScroll: true });
		}

		function setTextState(text, start, end, count) {
			textCount = count;
			if (!textField) {
				return;
			}
			if (textField.value !== text) {
				textField.value = text;
			}
			textField.setSelectionRange(unitsBefore(text, start), unitsBefore(text, end));
		}

		function endText() {
			composingFrom = -1;
			if (textField) {
				const field = textField;
				textField = null;
				field.blur();
			}
			canvas?.focus({ preventScroll: true });
		}

		function canvasSize(entry) {
			const ratio = window.devicePixelRatio || 1;
			const exact = entry?.devicePixelContentBoxSize?.[0];
			if (exact) {
				return [exact.inlineSize, exact.blockSize, ratio];
			}
			const box = entry?.contentBoxSize?.[0];
			const rect = box ? { width: box.inlineSize, height: box.blockSize } : canvas.getBoundingClientRect();
			return [Math.round(rect.width * ratio), Math.round(rect.height * ratio), ratio];
		}

		function postSize(entry, force) {
			const size = canvasSize(entry);
			if (!force && posted && size.every((value, index) => value === posted[index])) {
				return;
			}
			posted = size;
			post({ kind: KIND_SIZE, values: [size[0], size[1]], axes: [size[2]] });
			measureInsets();
		}

		function snapRate(rate) {
			return COMMON_RATES.reduce((best, common) => (Math.abs(common - rate) < Math.abs(best - rate) ? common : best));
		}

		function measureRefresh() {
			const token = ++measuring;
			const times = [];
			const step = (time) => {
				if (token !== measuring || stopped) {
					return;
				}
				times.push(time);
				if (times.length <= REFRESH_FRAMES) {
					requestAnimationFrame(step);
					return;
				}
				const intervals = times.slice(1).map((at, index) => at - times[index]).sort((a, b) => a - b);
				const median = intervals[intervals.length >> 1];
				if (median > 0) {
					post({ kind: KIND_REFRESH, values: [snapRate(1000 / median)] });
				}
			};
			requestAnimationFrame(step);
		}

		// for a ratio change with no box change (another display)
		function watchRatio() {
			matchMedia(`(resolution: ${window.devicePixelRatio || 1}dppx)`).addEventListener("change", () => {
				postSize(null, false);
				measureRefresh();
				watchRatio();
			}, { once: true });
		}

		function watchCanvas() {
			canvas = document.querySelector(CANVAS);
			if (!canvas) {
				return;
			}
			listenToCanvas();
			postSize(null, true);
			const observer = new ResizeObserver((entries) => postSize(entries[entries.length - 1], false));
			try {
				observer.observe(canvas, { box: "device-pixel-content-box" });
			} catch {
				observer.observe(canvas);
			}
			watchRatio();
			measureRefresh();
		}

		function mountUserData() {
			FS.mkdir(USER_DATA);
			userData = FS.mount(IDBFS, { autoPersist: true }, USER_DATA).mount;
			// stamped 1 ms older when modified this ms (IDBFS diff by ms)
			const loadLocalEntry = IDBFS.loadLocalEntry;
			IDBFS.loadLocalEntry = (path, callback) => loadLocalEntry(path, (error, entry) => {
				if (entry && entry.timestamp.getTime() >= Date.now()) {
					entry.timestamp = new Date(Date.now() - 1);
				}
				callback(error, entry);
			});
			IDBFS.onAutoPersistStateChanged = (active) => {
				if (active && !persistAsked) {
					persistAsked = true;
					navigator.storage?.persist?.().catch(() => {});
				}
				writtenBack += active ? 0 : 1;
			};
			addRunDependency("shalltear-user-data");
			FS.syncfs(true, (error) => {
				if (error) {
					console.warn(`saved data couldn't be read: ${error}`);
				}
				removeRunDependency("shalltear-user-data");
			});
		}

		function writeBackUserData() {
			if (userData) {
				IDBFS.queuePersist(userData);
			}
		}

		function listen() {
			document.addEventListener("visibilitychange", (event) => {
				setVisible(document.visibilityState === "visible", CAUSE_VISIBILITY_CHANGE, event);
				if (document.visibilityState !== "visible") {
					writeBackUserData();
				} else {
					acquireWake();
					if (canvas) {
						measureRefresh();
					}
				}
			});
			document.addEventListener("fullscreenchange", (event) => {
				const shown = document.fullscreenElement?.contains(canvas) ?? false;
				post({ kind: KIND_FULLSCREEN, values: [shown ? 1 : 0], time: now(event) });
			});
			document.addEventListener("pointerlockchange", (event) => {
				const locked = canvas !== null && document.pointerLockElement === canvas;
				if (!locked && lockWanted) {
					keysDown.clear();
					mouseButtonsDown.clear();
				}
				post({ kind: KIND_POINTER_LOCK, values: [locked ? 1 : 0], time: now(event) });
				// lock released by browser asked again at next key press/click
				if (!locked && lockWanted) {
					pending.set("lock", { kind: LOCK_POINTER, text: "" });
				}
			});
			document.addEventListener("pointerlockerror", () => lockWanted && refuse({ kind: LOCK_POINTER, text: "" }));
			window.addEventListener("keydown", performPending, true);
			window.addEventListener("pointerdown", performPending, true);
			window.addEventListener("pointerup", onWindowMouseUp);
			window.addEventListener("mouseup", onWindowMouseUp);
			window.addEventListener("pointerup", resumeAudio, true);
			window.addEventListener("touchend", resumeAudio, true);
			window.addEventListener("keydown", onKey, true);
			window.addEventListener("keyup", onKey, true);
			document.addEventListener("paste", (event) => {
				pasted = { text: event.clipboardData?.getData("text/plain") ?? "", time: performance.now() };
			});
			window.addEventListener("devicemotion", noteMotion, { passive: true });
			window.addEventListener("pagehide", (event) => {
				setVisible(false, CAUSE_PAGE_TRANSITION, event);
				writeBackUserData();
			});
			window.addEventListener("pageshow", (event) => {
				if (event.persisted) {
					setVisible(document.visibilityState === "visible", CAUSE_PAGE_TRANSITION, event);
				}
			});
			window.addEventListener("focus", (event) => setFocus(true, event));
			window.addEventListener("blur", (event) => {
				keysDown.clear();
				mouseButtonsDown.clear();
				setFocus(false, event);
			});
			setVisible(document.visibilityState === "visible", CAUSE_VISIBILITY_CHANGE);
			setFocus(document.hasFocus());
			watchCanvas();
			watchPads();
		}

		function check(layout) {
			const capacity = layout.capacity >>> 0;
			if (layout.version === RING_VERSION && layout.recordBytes === RECORD_BYTES && capacity > 0 &&
				(capacity & (capacity - 1)) === 0) {
				return "";
			}
			return `The game's script and module are from 2 builds (event ring version ${layout.version} with ` +
				`${layout.recordBytes} B records in the module, version ${RING_VERSION} with ${RECORD_BYTES} B records ` +
				"in the script). Reload the page.";
		}

		function show(id, text) {
			const element = document.getElementById(id);
			if (element) {
				for (const slot of element.querySelectorAll("[data-shalltear-text]")) {
					slot.textContent = text;
				}
				element.hidden = false;
			}
		}

		function hide(id) {
			const element = document.getElementById(id);
			if (element) {
				element.hidden = true;
			}
		}

		function showErrorDialog(title, text) {
			const dialog = document.createElement("dialog");
			const heading = document.createElement("h3");
			const message = document.createElement("p");
			const close = document.createElement("button");
			heading.textContent = title;
			message.textContent = text;
			message.style.whiteSpace = "pre-line";
			close.textContent = "OK";
			close.onclick = () => dialog.close();
			dialog.onclose = () => {
				--openDialogs;
				dialog.remove();
			};
			dialog.append(heading, message, close);
			document.body.append(dialog);
			++openDialogs;
			dialog.showModal();
			return true;
		}

		function send(path, body) {
			sending = sending.then(() => fetch(path, { method: "POST", body: body })).catch(() => {});
		}

		function flushLines() {
			clearTimeout(lineTimer);
			lineTimer = 0;
			if (lines.length > 0) {
				send("/log", lines.join("\n"));
				lines.length = 0;
			}
		}

		function report(text, level) {
			let line = String(text);
			if (line.charCodeAt(0) === 1) {
				level = Number(line[1]);
				line = line.slice(2);
			}
			for (const part of line.split("\n")) {
				lines.push(`${LOG_LEVELS[level] ?? "info"} ${part}`);
			}
			if (lines.length >= LOG_BATCH_LINES) {
				flushLines();
			} else {
				lineTimer ||= setTimeout(flushLines, LOG_BATCH_MS);
			}
		}

		function ended(code) {
			if (stopped) {
				return;
			}
			stopped = true;
			console.info(`the game ended (exit code ${code})`);
			hide("shalltear-progress");
			show("shalltear-ended", String(code));
			if (forwarding) {
				flushLines();
				send("/exit", String(code));
			}
		}

		function failed(message) {
			if (stopped) {
				return;
			}
			stopped = true;
			console.error(`the game stopped: ${message}`);
			hide("shalltear-progress");
			show("shalltear-error", `The game stopped with an error: ${message}`);
			if (forwarding) {
				flushLines();
				send("/abort", message);
			}
		}

		function attach() {
			hide("shalltear-progress");
			// a module without window backend has no event ring
			if (typeof _ShalltearWebRingLayout !== "function") {
				return;
			}
			const at = _ShalltearWebRingLayout() >>> 0;
			const words = new Uint32Array(wasmMemory.buffer, at, 4);
			const layout = { version: words[0], recordBytes: words[1], capacity: words[2], address: words[3] };
			const problem = check(layout);
			if (problem) {
				failed(problem);
				abort(problem);
			}
			ring = layout;
			padSlots = typeof _ShalltearWebPadSlots === "function" ? _ShalltearWebPadSlots() >>> 0 : 0;
			listen();
		}

		if (!Module["arguments"]) {
			Module["arguments"] = (query.get("args") ?? "").split(" ").filter((part) => part.length > 0);
		}
		if (!Module["thisProgram"]) {
			const file = _scriptName ? new URL(_scriptName, location.href).pathname.split("/").pop() : "";
			Module["thisProgram"] = `/game/${file.endsWith(".js") ? file.slice(0, -3) : "player"}.wasm`;
		}
		if (query.get("log") === "1" && !Module["print"] && !Module["printErr"]) {
			forwarding = true;
			Module["print"] = (text) => report(text, 2);
			Module["printErr"] = (text) => report(text, 4);
		}
		const pageAbort = Module["onAbort"];
		Module["onAbort"] = (what) => {
			failed(String(what));
			pageAbort?.(what);
		};
		window.addEventListener("error", (event) => {
			if (!_scriptName || event.filename === _scriptName) {
				if (forwarding && event.error?.stack) {
					report(event.error.stack, 5);
				}
				failed(event.error?.message ?? event.message);
			}
		});
		Module["preRun"] = [].concat(Module["preRun"] ?? [], mountUserData);
		const pageInitialized = Module["onRuntimeInitialized"];
		Module["onRuntimeInitialized"] = () => {
			attach();
			pageInitialized?.();
		};
		Module["shalltearPage"] = {
			post, check, ended, failed, snapRate, pending: () => backlog.length, writtenBack: () => writtenBack,
			postSize: () => canvas && postSize(null, true), measureRefresh,
			postFocus: () => post({ kind: KIND_FOCUS, values: [focused ? 1 : 0] }),
			request, setCursor, pastedText, readClipboard, keepAwake, hasAPI, vibrate, sensors, beginText, setTextState, endText,
			setAudio, audioContext: () => audioContext, showErrorDialog,
		};
	})();
}
