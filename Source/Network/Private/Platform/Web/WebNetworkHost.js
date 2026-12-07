addToLibrary({
	// must match WebHTTP.cpp's Transfer + Stage
	$shalltearFetchLayout: { headerBytes: 16, chunkBytes: 262144, head: 1, chunk: 2, done: 3, failed: 4 },

	$shalltearFetches: {},

	$shalltearFetchWrite__deps: ["$shalltearFetchLayout"],
	$shalltearFetchWrite: (transfer, stage, bytes, status, total) => {
		const words = new Int32Array(wasmMemory.buffer, transfer, 4);
		if (bytes) {
			new Uint8Array(wasmMemory.buffer, transfer + shalltearFetchLayout.headerBytes, bytes.length).set(bytes);
			words[2] = bytes.length;
		}
		if (status !== undefined) {
			words[1] = status;
			words[3] = total;
		}
		Atomics.store(words, 0, stage);
		Atomics.notify(words, 0);
	},

	// final stage written once, buffer untouched (a chunk may be in use)
	$shalltearFetchFinish__deps: ["$shalltearFetches", "$shalltearFetchWrite"],
	$shalltearFetchFinish: (transfer, stage) => {
		const state = shalltearFetches[transfer];
		if (!state || state.ended) {
			return;
		}
		state.ended = true;
		delete shalltearFetches[transfer];
		shalltearFetchWrite(transfer, stage, null);
	},

	ShalltearHostFetch__proxy: "async",
	ShalltearHostFetch__deps: ["$shalltearFetches", "$shalltearFetchLayout", "$shalltearFetchWrite", "$shalltearFetchFinish", "$UTF8ToString"],
	ShalltearHostFetch: (transfer, method, url, headers, body, bodyLength, follow) => {
		const layout = shalltearFetchLayout;
		const state = { controller: new AbortController(), reader: null, rest: null, ended: false };
		shalltearFetches[transfer] = state;
		const init = { method: UTF8ToString(method), headers: [], signal: state.controller.signal, redirect: follow ? "follow" : "error" };
		for (const line of UTF8ToString(headers).split("\n")) {
			const colon = line.indexOf(":");
			if (colon > 0) {
				init.headers.push([line.slice(0, colon), line.slice(colon + 1).trim()]);
			}
		}
		if (bodyLength > 0) {
			init.body = new Uint8Array(wasmMemory.buffer, body, bodyLength).slice();
		}
		fetch(UTF8ToString(url), init).then((response) => {
			if (state.ended) {
				return;
			}
			state.reader = response.body?.getReader() ?? null;
			let head = `${response.url}\n`;
			response.headers.forEach((value, name) => {
				head += `${name}: ${value}\n`;
			});
			const length = Number(response.headers.get("content-length") ?? 0);
			const total = response.headers.has("content-encoding") || !Number.isFinite(length) ? 0 : length;
			shalltearFetchWrite(transfer, layout.head, new TextEncoder().encode(head).subarray(0, layout.chunkBytes), response.status, total);
		}).catch(() => shalltearFetchFinish(transfer, layout.failed));
	},

	ShalltearHostFetchNext__proxy: "async",
	ShalltearHostFetchNext__deps: ["$shalltearFetches", "$shalltearFetchLayout", "$shalltearFetchWrite", "$shalltearFetchFinish"],
	ShalltearHostFetchNext: (transfer) => {
		const layout = shalltearFetchLayout;
		const state = shalltearFetches[transfer];
		if (!state || state.ended) {
			return;
		}
		const deliver = (bytes) => {
			state.rest = bytes.length > layout.chunkBytes ? bytes.subarray(layout.chunkBytes) : null;
			shalltearFetchWrite(transfer, layout.chunk, bytes.subarray(0, layout.chunkBytes));
		};
		if (state.rest) {
			deliver(state.rest);
			return;
		}
		if (!state.reader) {
			shalltearFetchFinish(transfer, layout.done);
			return;
		}
		const read = () => state.reader.read().then(({ done, value }) => {
			if (state.ended) {
				return;
			}
			if (done) {
				shalltearFetchFinish(transfer, layout.done);
			} else if (value.length === 0) {
				read();
			} else {
				deliver(value);
			}
		}).catch(() => shalltearFetchFinish(transfer, layout.failed));
		read();
	},

	ShalltearHostFetchAbort__proxy: "async",
	ShalltearHostFetchAbort__deps: ["$shalltearFetches", "$shalltearFetchLayout", "$shalltearFetchFinish"],
	ShalltearHostFetchAbort: (transfer) => {
		const state = shalltearFetches[transfer];
		if (state) {
			state.controller.abort();
			shalltearFetchFinish(transfer, shalltearFetchLayout.failed);
		}
	},

});
