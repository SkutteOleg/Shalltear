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

	ShalltearTestsPagePrinted__proxy: "sync",
	ShalltearTestsPagePrinted__deps: ["$UTF8ToString"],
	ShalltearTestsPagePrinted: (text) => (Module["printed"] ?? []).includes(UTF8ToString(text)) ? 1 : 0,
});
