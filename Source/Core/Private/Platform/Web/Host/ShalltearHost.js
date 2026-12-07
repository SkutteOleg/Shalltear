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
	ShalltearHostWriteLog__deps: ["$UTF8ToString"],
	ShalltearHostWriteLog: (level, text, length) => {
		const line = UTF8ToString(text, length);
		console[level >= 4 ? "error" : level === 3 ? "warn" : level === 2 ? "info" : "debug"](line);
		if (Module["print"]) {
			(level >= 3 ? err : out)(line);
		}
	},

	ShalltearHostShowEnded__proxy: "sync",
	ShalltearHostShowEnded: (code) => Module["shalltearPage"]?.ended(code),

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
