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
		const LOG_BATCH_LINES = 256;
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
		let pasted = null;
		let wake = null;
		let wakeWanted = false;
		let motion = null;
		const motionSeen = { acceleration: false, rotation: false };
		let insetProbe = null;
		let postedInsets = null;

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
			if (record.kind === KIND_POINTER_MOVE && last >= 0 && backlog[last].kind === KIND_POINTER_MOVE) {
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
		function performPending() {
			for (const waiting of [...pending.values()]) {
				perform(waiting);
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
				post({ kind: KIND_POINTER_LOCK, values: [locked ? 1 : 0], time: now(event) });
				// lock released by browser asked again at next key press/click
				if (!locked && lockWanted) {
					pending.set("lock", { kind: LOCK_POINTER, text: "" });
				}
			});
			document.addEventListener("pointerlockerror", () => lockWanted && refuse({ kind: LOCK_POINTER, text: "" }));
			window.addEventListener("keydown", performPending, true);
			window.addEventListener("pointerdown", performPending, true);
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
			window.addEventListener("blur", (event) => setFocus(false, event));
			setVisible(document.visibilityState === "visible", CAUSE_VISIBILITY_CHANGE);
			setFocus(document.hasFocus());
			watchCanvas();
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

		function report(text) {
			lines.push(String(text));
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
			show("shalltear-error", message);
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
			Module["print"] = report;
			Module["printErr"] = report;
		}
		const pageAbort = Module["onAbort"];
		Module["onAbort"] = (what) => {
			failed(String(what));
			pageAbort?.(what);
		};
		window.addEventListener("error", (event) => {
			if (!_scriptName || event.filename === _scriptName) {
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
			request, setCursor, pastedText, readClipboard, keepAwake, hasAPI, vibrate, sensors,
		};
	})();
}
