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
			Module["shalltearPage"].post({ kind: moveKind, values: [move] });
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
		document.querySelector("#canvas").dispatchEvent(new KeyboardEvent("keydown", { key: "a", code: "KeyA", bubbles: true }));
	},

	ShalltearTestsClick__proxy: "sync",
	ShalltearTestsClick: () => {
		document.querySelector("#canvas").dispatchEvent(new PointerEvent("pointerdown", { pointerType: "mouse", bubbles: true }));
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

	ShalltearTestsPagePrinted__proxy: "sync",
	ShalltearTestsPagePrinted__deps: ["$UTF8ToString"],
	ShalltearTestsPagePrinted: (text) => (Module["printed"] ?? []).includes(UTF8ToString(text)) ? 1 : 0,
});
