addToLibrary({
	ShalltearHostExecutablePath__proxy: "sync",
	ShalltearHostExecutablePath__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostExecutablePath: (buffer, capacity) => {
		stringToUTF8(thisProgram, buffer, capacity);
		return lengthBytesUTF8(thisProgram);
	},

	$shalltearWorkDone: null,
	// Chrome's rejection after a lost GPU process, unhandled by emdawnwebgpu
	ShalltearHostSettleWorkDone__deps: ["$shalltearWorkDone"],
	ShalltearHostSettleWorkDone: () => {
		const prototype = globalThis.GPUQueue?.prototype;
		if (!prototype || shalltearWorkDone) {
			return;
		}
		shalltearWorkDone = prototype.onSubmittedWorkDone;
		prototype.onSubmittedWorkDone = function () {
			return shalltearWorkDone.call(this).catch(() => {});
		};
	},

	ShalltearHostLanguage__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostLanguage: (buffer, capacity) => {
		const language = navigator.languages?.[0] ?? navigator.language ?? "";
		stringToUTF8(language, buffer, capacity);
		return lengthBytesUTF8(language);
	},

	// level in LogLevel's order (Trace, Debug, Info, Warn, Error, Fatal)
	ShalltearHostWriteLog__deps: ["$UTF8ToString", "$shalltearCrashStack"],
	ShalltearHostWriteLog: (level, text, length) => {
		const line = UTF8ToString(text, length);
		console[level >= 4 ? "error" : level === 3 ? "warn" : level === 2 ? "info" : "debug"](line);
		if (Module["print"]) {
			// \u0001 + level, read back by ShalltearPage's log forwarding
			(level >= 3 ? err : out)(`\u0001${level}${line}`);
		}
	},

	$shalltearCrashStack: null,
#if !ASSERTIONS
	// a worker's crash stack, printed by Emscripten only with assertions
	$shalltearCrashStack__postset: 'if (ENVIRONMENT_IS_PTHREAD) self.addEventListener("error", ({error}) => { if (error?.stack) { ' +
		'if (!error.stack.startsWith(String(error))) err(String(error)); err(error.stack); } });',
#endif

	ShalltearHostShowEnded__proxy: "sync",
	ShalltearHostShowEnded: (code) => Module["shalltearPage"]?.ended(code),

	ShalltearHostRequest__proxy: "async",
	ShalltearHostRequest: (kind) => {
		Module["shalltearPage"]?.request(kind, "");
	},

	// sync: text read before caller frees it
	ShalltearHostRequestText__proxy: "sync",
	ShalltearHostRequestText__deps: ["$UTF8ToString"],
	ShalltearHostRequestText: (kind, text) => Module["shalltearPage"]?.request(kind, UTF8ToString(text)) ?? 0,

	ShalltearHostShowErrorDialog__proxy: "sync",
	ShalltearHostShowErrorDialog__deps: ["$UTF8ToString"],
	ShalltearHostShowErrorDialog: (title, text) => (Module["shalltearPage"]?.showErrorDialog(UTF8ToString(title), UTF8ToString(text)) ? 1 : 0),

	ShalltearHostSetCursor__proxy: "async",
	ShalltearHostSetCursor: (index) => Module["shalltearPage"]?.setCursor(index),

	ShalltearHostSetTitle__proxy: "sync",
	ShalltearHostSetTitle__deps: ["$UTF8ToString"],
	ShalltearHostSetTitle: (text) => {
		document.title = UTF8ToString(text);
	},

	// malloc'd copy freed by caller, or 0
	ShalltearHostPastedText__proxy: "sync",
	ShalltearHostPastedText__deps: ["$stringToNewUTF8"],
	ShalltearHostPastedText: () => {
		const text = Module["shalltearPage"]?.pastedText();
		return text == null ? 0 : stringToNewUTF8(text);
	},

	// status: 0 until answered, then a malloc'd copy or -1
	ShalltearHostReadClipboard__proxy: "async",
	ShalltearHostReadClipboard__deps: ["$stringToNewUTF8"],
	ShalltearHostReadClipboard: (status) => {
		const answer = (value) => {
			const word = new Int32Array(wasmMemory.buffer, status, 1);
			Atomics.store(word, 0, value);
			Atomics.notify(word, 0);
		};
		const read = Module["shalltearPage"]?.readClipboard();
		if (!read) {
			answer(-1);
			return;
		}
		read.then((text) => answer(stringToNewUTF8(text)), () => answer(-1));
	},

	ShalltearHostHasAPI__proxy: "sync",
	ShalltearHostHasAPI: (kind) => (Module["shalltearPage"]?.hasAPI(kind) ? 1 : 0),

	ShalltearHostKeepAwake__proxy: "async",
	ShalltearHostKeepAwake: (on) => Module["shalltearPage"]?.keepAwake(on !== 0),

	ShalltearHostVibrate__proxy: "async",
	ShalltearHostVibrate: (milliseconds) => Module["shalltearPage"]?.vibrate(milliseconds),

	$shalltearCopyText__deps: ["$stringToNewUTF8", "$lengthBytesUTF8"],
	$shalltearCopyText__postset: 'Module["shalltearCopyText"] = shalltearCopyText;',
	$shalltearCopyText: (text) => [stringToNewUTF8(text), lengthBytesUTF8(text)],

	ShalltearHostTextBegin__proxy: "sync",
	ShalltearHostTextBegin__deps: ["$UTF8ToString", "$shalltearCopyText"],
	ShalltearHostTextBegin: (kind, multiline, text, start, end, count) =>
		Module["shalltearPage"]?.beginText(kind, multiline !== 0, UTF8ToString(text), start, end, count),

	ShalltearHostTextSetState__proxy: "sync",
	ShalltearHostTextSetState__deps: ["$UTF8ToString"],
	ShalltearHostTextSetState: (text, start, end, count) => Module["shalltearPage"]?.setTextState(UTF8ToString(text), start, end, count),

	ShalltearHostTextEnd__proxy: "sync",
	ShalltearHostTextEnd: () => Module["shalltearPage"]?.endText(),

	ShalltearHostSensors__proxy: "async",
	ShalltearHostSensors: (on, slots) => Module["shalltearPage"]?.sensors(on !== 0, slots),

	ShalltearHostAwaitFrame__async: "auto",
	ShalltearHostAwaitFrame: (timeout) => new Promise((resolve) => {
		let timer = 0;
		const frame = requestAnimationFrame((time) => {
			clearTimeout(timer);
			resolve(performance.timeOrigin + time);
		});
		timer = setTimeout(() => {
			cancelAnimationFrame(frame);
			resolve(-1);
		}, timeout);
	}),

	ShalltearHostOpenContent__proxy: "sync",
	ShalltearHostOpenContent__deps: ["$UTF8ToString", "$stringToUTF8", "$lengthBytesUTF8", "$setValue"],
	ShalltearHostOpenContent: (path, address, capacity, size) => {
		const entry = Module["shalltearContent"]?.[UTF8ToString(path)];
		if (!entry) {
			return 0;
		}
		stringToUTF8(entry.url, address, capacity);
		setValue(size, entry.size, "double");
		return lengthBytesUTF8(entry.url);
	},

	ShalltearHostTracing__proxy: "sync",
	ShalltearHostTracing: () => (new URLSearchParams(location.search).get("trace") === "1" ? 1 : 0),

	$shalltearTraceStarts: [],
	ShalltearHostTraceBegin__deps: ["$shalltearTraceStarts", "$UTF8ToString"],
	ShalltearHostTraceBegin: (name) => {
		shalltearTraceStarts.push([UTF8ToString(name), performance.now()]);
	},
	ShalltearHostTraceEnd__deps: ["$shalltearTraceStarts"],
	ShalltearHostTraceEnd: () => {
		const started = shalltearTraceStarts.pop();
		if (started) {
			performance.measure(started[0], { start: started[1], end: performance.now() });
		}
	},

	$shalltearContentBlobs: {},
	// Blobs not shared between threads, 1 fetched per thread by address
	ShalltearHostReadContent__deps: ["$UTF8ToString", "$shalltearContentBlobs"],
	ShalltearHostReadContent: (address, offset, out, size) => {
		const url = UTF8ToString(address);
		let blob = shalltearContentBlobs[url];
		if (!blob) {
			const request = new XMLHttpRequest();
			request.open("GET", url, false);
			request.responseType = "blob";
			try {
				request.send();
			} catch {
				return 0;
			}
			if (request.status !== 200 || !(request.response instanceof Blob)) {
				return 0;
			}
			blob = shalltearContentBlobs[url] = request.response;
		}
		const bytes = new FileReaderSync().readAsArrayBuffer(blob.slice(offset, offset + size));
		if (bytes.byteLength !== size) {
			return 0;
		}
		new Uint8Array(wasmMemory.buffer, out, size).set(new Uint8Array(bytes));
		return 1;
	},
});
