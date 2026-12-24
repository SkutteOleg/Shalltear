addToLibrary({
	ShalltearTestsListThreads__proxy: "sync",
	ShalltearTestsListThreads__deps: ["$PThread", "$setValue"],
	ShalltearTestsListThreads: (out, capacity) => {
		const threads = Object.keys(PThread.pthreads);
		threads.slice(0, capacity).forEach((thread, index) => setValue(out + index * 4, Number(thread), "i32"));
		return threads.length;
	},

	ShalltearTestsPostRecord__proxy: "sync",
	ShalltearTestsPostRecord: (kind, first, second) => Module["shalltearPage"].post({ kind, values: [first, second] }),

	ShalltearTestsPostValues__proxy: "sync",
	ShalltearTestsPostValues: (kind, first, second, third, fourth) => Module["shalltearPage"].post({ kind, values: [first, second, third, fourth] }),

	ShalltearTestsPostScaled__proxy: "sync",
	ShalltearTestsPostScaled: (kind, first, second, axis) => Module["shalltearPage"].post({ kind, values: [first, second], axes: [axis] }),

	ShalltearTestsRepostSize__proxy: "sync",
	ShalltearTestsRepostSize: () => Module["shalltearPage"].postSize(),

	ShalltearTestsAudioState__proxy: "sync",
	ShalltearTestsAudioState: () => ["suspended", "running", "closed"].indexOf(Module["shalltearPage"].audioContext()?.state) + 1,

	ShalltearTestsAudioSuspend__proxy: "sync",
	ShalltearTestsAudioSuspend: () => {
		Module["shalltearPage"].audioContext()?.suspend();
	},

	ShalltearTestsOrigin__proxy: "sync",
	ShalltearTestsOrigin__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsOrigin: (buffer, size) => {
		stringToUTF8(location.origin, buffer, size);
		return lengthBytesUTF8(location.origin);
	},

	ShalltearTestsRepostFocus__proxy: "sync",
	ShalltearTestsRepostFocus: () => Module["shalltearPage"].postFocus(),

	ShalltearTestsMeasureRefresh__proxy: "sync",
	ShalltearTestsMeasureRefresh: () => Module["shalltearPage"].measureRefresh(),

	ShalltearTestsCanvasPresents__proxy: "sync",
	ShalltearTestsCanvasPresents: () => Module["shalltearCanvasPresents"] ?? 0,

	ShalltearTestsSnapRate__proxy: "sync",
	ShalltearTestsSnapRate: (rate) => Module["shalltearPage"].snapRate(rate),

	$shalltearTestsFrames: null,
	ShalltearTestsHoldFrames__deps: ["$shalltearTestsFrames"],
	ShalltearTestsHoldFrames: (hold) => {
		shalltearTestsFrames ??= self.requestAnimationFrame;
		self.requestAnimationFrame = hold ? () => 0 : shalltearTestsFrames;
	},

	$shalltearTestsSubmits: null,
	ShalltearTestsCountSubmits__deps: ["$shalltearTestsSubmits"],
	ShalltearTestsCountSubmits: () => {
		if (!shalltearTestsSubmits) {
			shalltearTestsSubmits = { count: 0 };
			const submit = GPUQueue.prototype.submit;
			GPUQueue.prototype.submit = function (buffers) {
				shalltearTestsSubmits.count += 1;
				return submit.call(this, buffers);
			};
		}
		const count = shalltearTestsSubmits.count;
		shalltearTestsSubmits.count = 0;
		return count;
	},

	ShalltearTestsSaveFile__deps: ["$UTF8ToString"],
	ShalltearTestsSaveFile: (name, bytes, size) => {
		const request = new XMLHttpRequest();
		request.open("POST", `/file/${encodeURIComponent(UTF8ToString(name))}`, false);
		try {
			request.send(new Uint8Array(wasmMemory.buffer, bytes, size).slice());
		} catch {
			return 0;
		}
		return request.status === 204 ? 1 : 0;
	},

	ShalltearTestsPostLater__proxy: "sync",
	ShalltearTestsPostLater: (kind, first, delay) => {
		setTimeout(() => Module["shalltearPage"].post({ kind, values: [first] }), delay);
	},

	ShalltearTestsPostMoves__proxy: "sync",
	ShalltearTestsPostMoves: (moveKind, otherKind, moves, otherEvery) => {
		let others = 0;
		for (let move = 0; move < moves; ++move) {
			Module["shalltearPage"].post({ kind: moveKind, values: [move], axes: [0, 1, 0] });
			if ((move + 1) % otherEvery === 0) {
				Module["shalltearPage"].post({ kind: otherKind, values: [others++] });
			}
		}
		return others;
	},

	ShalltearTestsPending__proxy: "sync",
	ShalltearTestsPending: () => Module["shalltearPage"].pending(),

	ShalltearTestsCheckLayout__proxy: "sync",
	ShalltearTestsCheckLayout__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsCheckLayout: (version, recordBytes, capacity, buffer, size) => {
		const problem = Module["shalltearPage"].check({ version, recordBytes, capacity });
		stringToUTF8(problem, buffer, size);
		return lengthBytesUTF8(problem);
	},

	ShalltearTestsPageLanguage__proxy: "sync",
	ShalltearTestsPageLanguage__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsPageLanguage: (buffer, size) => {
		const language = navigator.languages?.[0] ?? navigator.language ?? "";
		stringToUTF8(language, buffer, size);
		return lengthBytesUTF8(language);
	},

	ShalltearTestsLastConsoleLine__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsLastConsoleLine: (buffer, size) => {
		const lines = Module["shalltearConsole"] ?? [];
		const last = lines[lines.length - 1] ?? "";
		stringToUTF8(last, buffer, size);
		return lengthBytesUTF8(last);
	},

	ShalltearTestsAddContent__proxy: "sync",
	ShalltearTestsAddContent__deps: ["$UTF8ToString"],
	ShalltearTestsAddContent: (path, bytes, size) => {
		const blob = new Blob([new Uint8Array(wasmMemory.buffer, bytes, size).slice()]);
		(Module["shalltearContent"] ??= {})[UTF8ToString(path)] = { url: URL.createObjectURL(blob), size: blob.size };
	},

	ShalltearTestsRemoveContent__proxy: "sync",
	ShalltearTestsRemoveContent__deps: ["$UTF8ToString"],
	ShalltearTestsRemoveContent: (path) => {
		const name = UTF8ToString(path);
		const entry = Module["shalltearContent"]?.[name];
		if (entry) {
			URL.revokeObjectURL(entry.url);
			delete Module["shalltearContent"][name];
		}
	},

	ShalltearTestsWrittenBack__proxy: "sync",
	ShalltearTestsWrittenBack: () => Module["shalltearPage"].writtenBack(),

	ShalltearTestsReloaded__proxy: "sync",
	ShalltearTestsReloaded: () => (new URLSearchParams(location.search).get("reload") === "1" ? 1 : 0),

	$shalltearTestsStandIn: null,
	ShalltearTestsInstallStandIns__proxy: "sync",
	ShalltearTestsInstallStandIns__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsInstallStandIns: (refusals, missing) => {
		const state = { calls: [], refusals, fullscreen: null, lock: null, clipboard: "", saved: [] };
		const replace = (target, name, descriptor) => {
			state.saved.push([target, name, Object.getOwnPropertyDescriptor(target, name)]);
			Object.defineProperty(target, name, { configurable: true, writable: true, ...descriptor });
		};
		const allowed = (name) => {
			state.calls.push(name);
			if (state.refusals > 0) {
				state.refusals--;
				return false;
			}
			return true;
		};
		const refusal = () => Promise.reject(new DOMException("refused", "NotAllowedError"));
		replace(Element.prototype, "requestFullscreen", {
			value: function () {
				if (!allowed("requestFullscreen")) {
					return refusal();
				}
				state.fullscreen = this;
				document.dispatchEvent(new Event("fullscreenchange"));
				return Promise.resolve();
			},
		});
		replace(document, "exitFullscreen", {
			value: () => {
				state.calls.push("exitFullscreen");
				state.fullscreen = null;
				document.dispatchEvent(new Event("fullscreenchange"));
				return Promise.resolve();
			},
		});
		replace(Element.prototype, "requestPointerLock", {
			value: function () {
				if (!allowed("requestPointerLock")) {
					return refusal();
				}
				state.lock = this;
				document.dispatchEvent(new Event("pointerlockchange"));
				return Promise.resolve();
			},
		});
		replace(document, "exitPointerLock", {
			value: () => {
				state.calls.push("exitPointerLock");
				state.lock = null;
				document.dispatchEvent(new Event("pointerlockchange"));
			},
		});
		Object.defineProperty(document, "fullscreenElement", { configurable: true, get: () => state.fullscreen });
		Object.defineProperty(document, "pointerLockElement", { configurable: true, get: () => state.lock });
		replace(navigator, "clipboard", {
			value: {
				writeText: (text) => {
					if (!allowed("writeText")) {
						return refusal();
					}
					state.clipboard = text;
					return Promise.resolve();
				},
				readText: () => {
					state.calls.push("readText");
					return Promise.resolve(state.clipboard);
				},
			},
		});
		replace(window, "open", {
			value: (url) => {
				state.calls.push(`open ${url}`);
				return {};
			},
		});
		if (missing) {
			replace(navigator, "vibrate", { value: undefined });
			replace(navigator, "wakeLock", { value: undefined });
			replace(self, "DeviceMotionEvent", { value: undefined });
		} else {
			replace(navigator, "vibrate", {
				value: (milliseconds) => {
					state.calls.push(`vibrate ${milliseconds}`);
					return true;
				},
			});
			replace(navigator, "wakeLock", {
				value: {
					request: () => {
						state.calls.push("wakeLock");
						return Promise.resolve({ release: () => Promise.resolve(), addEventListener: () => {} });
					},
				},
			});
		}
		shalltearTestsStandIn = state;
	},

	ShalltearTestsRemoveStandIns__proxy: "sync",
	ShalltearTestsRemoveStandIns__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsRemoveStandIns: () => {
		const state = shalltearTestsStandIn;
		if (!state) {
			return;
		}
		delete document.fullscreenElement;
		delete document.pointerLockElement;
		for (const [target, name, descriptor] of state.saved.reverse()) {
			if (descriptor) {
				Object.defineProperty(target, name, descriptor);
			} else {
				delete target[name];
			}
		}
		shalltearTestsStandIn = null;
	},

	ShalltearTestsSetClipboard__proxy: "sync",
	ShalltearTestsSetClipboard__deps: ["$shalltearTestsStandIn", "$UTF8ToString"],
	ShalltearTestsSetClipboard: (text) => {
		if (shalltearTestsStandIn) {
			shalltearTestsStandIn.clipboard = UTF8ToString(text);
		}
	},

	ShalltearTestsPressKey__proxy: "sync",
	ShalltearTestsPressKey: () => {
		const canvas = document.querySelector("#canvas");
		canvas.dispatchEvent(new KeyboardEvent("keydown", { key: "a", code: "KeyA", bubbles: true }));
		canvas.dispatchEvent(new KeyboardEvent("keyup", { key: "a", code: "KeyA", bubbles: true }));
	},

	ShalltearTestsTypeLater__proxy: "sync",
	ShalltearTestsTypeLater: (records, delay) => {
		setTimeout(() => {
			const canvas = document.querySelector("#canvas");
			for (let index = 0; index < records; ++index) {
				const letter = String.fromCharCode(65 + (Math.floor(index / 2) % 26));
				canvas.dispatchEvent(new KeyboardEvent(index % 2 === 0 ? "keydown" : "keyup", {
					key: letter.toLowerCase(), code: `Key${letter}`, bubbles: true, cancelable: true,
				}));
			}
		}, delay);
	},

	ShalltearTestsClick__proxy: "sync",
	ShalltearTestsClick: () => {
		const canvas = document.querySelector("#canvas");
		canvas.dispatchEvent(new PointerEvent("pointerdown", { pointerType: "mouse", bubbles: true }));
		canvas.dispatchEvent(new PointerEvent("pointerup", { pointerType: "mouse", bubbles: true }));
	},

	ShalltearTestsDispatchKey__proxy: "sync",
	ShalltearTestsDispatchKey__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchKey: (type, key, code, shift) => {
		document.querySelector("#canvas").dispatchEvent(new KeyboardEvent(UTF8ToString(type), {
			key: UTF8ToString(key), code: UTF8ToString(code), shiftKey: shift !== 0, bubbles: true, cancelable: true,
		}));
	},

	ShalltearTestsDispatchPointer__proxy: "sync",
	ShalltearTestsDispatchPointer__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchPointer: (type, pointerType, id, x, y, pressure) => {
		const canvas = document.querySelector("#canvas");
		const rect = canvas.getBoundingClientRect();
		const ratio = window.devicePixelRatio || 1;
		canvas.dispatchEvent(new PointerEvent(UTF8ToString(type), {
			pointerType: UTF8ToString(pointerType), pointerId: id, clientX: rect.left + (x + 0.25) / ratio, clientY: rect.top + (y + 0.25) / ratio,
			pressure, button: 0, bubbles: true,
		}));
	},

	ShalltearTestsDispatchMousePointer__proxy: "sync",
	ShalltearTestsDispatchMousePointer__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchMousePointer: (type, button, buttons, x, y) => {
		const canvas = document.querySelector("#canvas");
		const rect = canvas.getBoundingClientRect();
		const ratio = window.devicePixelRatio || 1;
		canvas.dispatchEvent(new PointerEvent(UTF8ToString(type), {
			pointerType: "mouse", pointerId: 1, clientX: rect.left + (x + 0.25) / ratio, clientY: rect.top + (y + 0.25) / ratio,
			button, buttons, bubbles: true,
		}));
	},

	ShalltearTestsDispatchWindowMouseUp__proxy: "sync",
	ShalltearTestsDispatchWindowMouseUp: (button, buttons) => {
		window.dispatchEvent(new MouseEvent("mouseup", { button, buttons, bubbles: true }));
	},

	ShalltearTestsReadDialog__proxy: "sync",
	ShalltearTestsReadDialog__deps: ["$stringToUTF8"],
	ShalltearTestsReadDialog: (buffer, size) => {
		const parts = [...(document.querySelector("dialog[open]")?.children ?? [])];
		stringToUTF8(parts.map((part) => part.textContent).join("|"), buffer, size);
		return document.querySelectorAll("dialog").length;
	},

	ShalltearTestsCloseDialog__proxy: "sync",
	ShalltearTestsCloseDialog: () => document.querySelector("dialog[open] button")?.click(),

	ShalltearTestsDispatchWheel__proxy: "sync",
	ShalltearTestsDispatchWheel: (mode, deltaY) => {
		document.querySelector("#canvas").dispatchEvent(new WheelEvent("wheel", { deltaMode: mode, deltaY, bubbles: true, cancelable: true }));
	},

	ShalltearTestsPostFull__proxy: "sync",
	ShalltearTestsPostFull: (kind, flags, values, axes) => {
		Module["shalltearPage"].post({
			kind, flags, values: Array.from(new Int32Array(wasmMemory.buffer, values, 6)), axes: Array.from(new Float32Array(wasmMemory.buffer, axes, 6)),
		});
	},

	ShalltearTestsFakePad__proxy: "sync",
	ShalltearTestsFakePad__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsFakePad: (standard) => {
		const state = shalltearTestsStandIn;
		const buttons = Array.from({ length: 17 }, (_, index) => ({ pressed: index === 0, value: index === 0 ? 1 : 0 }));
		const pad = { connected: true, mapping: standard ? "standard" : "", buttons, axes: [0.5, 0, 0, 0] };
		state.saved.push([navigator, "getGamepads", Object.getOwnPropertyDescriptor(navigator, "getGamepads")]);
		Object.defineProperty(navigator, "getGamepads", { configurable: true, writable: true, value: () => [pad, null, null, null] });
	},

	ShalltearTestsChurnPads__proxy: "async",
	ShalltearTestsChurnPads: (milliseconds) => {
		const slots = _ShalltearWebPadSlots() >>> 0;
		const sequence = new Int32Array(wasmMemory.buffer, slots, 1);
		const end = performance.now() + milliseconds;
		for (let pass = 1; performance.now() < end; ++pass) {
			Atomics.add(sequence, 0, 1);
			for (let index = 0; index < 4; ++index) {
				const base = slots + 4 + index * 92;
				new Uint32Array(wasmMemory.buffer, base, 2).fill(1);
				new Float32Array(wasmMemory.buffer, base + 8, 21).fill(pass);
			}
			Atomics.add(sequence, 0, 1);
			for (const pause = performance.now() + 0.05; performance.now() < pause;) {
				continue;
			}
		}
	},

	ShalltearTestsPaste__proxy: "sync",
	ShalltearTestsPaste__deps: ["$UTF8ToString"],
	ShalltearTestsPaste: (text) => {
		const data = new DataTransfer();
		data.setData("text/plain", UTF8ToString(text));
		document.dispatchEvent(new ClipboardEvent("paste", { clipboardData: data, dataType: "text/plain", data: UTF8ToString(text), bubbles: true }));
	},

	ShalltearTestsReleaseLock__proxy: "sync",
	ShalltearTestsReleaseLock__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsReleaseLock: () => {
		shalltearTestsStandIn.lock = null;
		document.dispatchEvent(new Event("pointerlockchange"));
	},

	ShalltearTestsLeaveFullscreen__proxy: "sync",
	ShalltearTestsLeaveFullscreen__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsLeaveFullscreen: () => {
		shalltearTestsStandIn.fullscreen = null;
		document.dispatchEvent(new Event("fullscreenchange"));
	},

	ShalltearTestsCanvasCursor__proxy: "sync",
	ShalltearTestsCanvasCursor__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsCanvasCursor: (buffer, size) => {
		const cursor = document.querySelector("#canvas").style.cursor;
		stringToUTF8(cursor, buffer, size);
		return lengthBytesUTF8(cursor);
	},

	ShalltearTestsPageTitle__proxy: "sync",
	ShalltearTestsPageTitle__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsPageTitle: (buffer, size) => {
		stringToUTF8(document.title, buffer, size);
		return lengthBytesUTF8(document.title);
	},

	ShalltearTestsStandInCalls__proxy: "sync",
	ShalltearTestsStandInCalls__deps: ["$shalltearTestsStandIn", "$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsStandInCalls: (buffer, size) => {
		const calls = shalltearTestsStandIn?.calls.join(",") ?? "";
		stringToUTF8(calls, buffer, size);
		return lengthBytesUTF8(calls);
	},

	$shalltearTestsTextField: () => {
		const active = document.activeElement;
		return active && (active.tagName === "INPUT" || active.tagName === "TEXTAREA") ? active : null;
	},

	ShalltearTestsTextFocus__proxy: "sync",
	ShalltearTestsTextFocus__deps: ["$shalltearTestsTextField"],
	ShalltearTestsTextFocus: () => (shalltearTestsTextField() ? 1 : document.activeElement === document.querySelector("#canvas") ? 2 : 0),

	ShalltearTestsTextInfo__proxy: "sync",
	ShalltearTestsTextInfo__deps: ["$shalltearTestsTextField", "$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsTextInfo: (buffer, size) => {
		const field = shalltearTestsTextField();
		const info = field ? `${field.tagName} ${field.type ?? ""} ${field.inputMode} ${field.selectionStart}:${field.selectionEnd} ${field.value}` : "";
		stringToUTF8(info, buffer, size);
		return lengthBytesUTF8(info);
	},

	ShalltearTestsTextType__proxy: "sync",
	ShalltearTestsTextType__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextType: (text, start, end) => {
		const field = shalltearTestsTextField();
		if (field) {
			field.value = UTF8ToString(text);
			field.setSelectionRange(start, end);
			field.dispatchEvent(new InputEvent("input", { inputType: "insertText", bubbles: true }));
		}
	},

	ShalltearTestsTextSelect__proxy: "sync",
	ShalltearTestsTextSelect__deps: ["$shalltearTestsTextField"],
	ShalltearTestsTextSelect: (start, end) => shalltearTestsTextField()?.setSelectionRange(start, end),

	ShalltearTestsTextCompose__proxy: "sync",
	ShalltearTestsTextCompose__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextCompose: (type, text, caret) => {
		const field = shalltearTestsTextField();
		if (field) {
			const name = UTF8ToString(type);
			if (name !== "compositionstart") {
				field.value = UTF8ToString(text);
				field.setSelectionRange(caret, caret);
			}
			field.dispatchEvent(new CompositionEvent(name, { data: UTF8ToString(text), bubbles: true }));
		}
	},

	ShalltearTestsTextKey__proxy: "sync",
	ShalltearTestsTextKey__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextKey: (type, key, code) => {
		shalltearTestsTextField()?.dispatchEvent(new KeyboardEvent(UTF8ToString(type), {
			key: UTF8ToString(key), code: UTF8ToString(code), bubbles: true, cancelable: true,
		}));
	},

	ShalltearTestsCanvasMouseDownKept__proxy: "sync",
	ShalltearTestsCanvasMouseDownKept: () =>
		(document.querySelector("#canvas").dispatchEvent(new MouseEvent("mousedown", { bubbles: true, cancelable: true })) ? 1 : 0),

	ShalltearTestsPagePrinted__proxy: "sync",
	ShalltearTestsPagePrinted__deps: ["$UTF8ToString"],
	ShalltearTestsPagePrinted: (text) => (Module["printed"] ?? []).includes(UTF8ToString(text)) ? 1 : 0,
});
