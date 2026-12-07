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

	// must match WebWebSocket.cpp's PageEvent
	$shalltearSocketKinds: { opened: 1, text: 2, bytes: 3, closed: 4, failed: 5, maxMessage: 16777216 },

	$shalltearSockets: {},

	$shalltearSocketEvent__deps: ["ShalltearWebSocketEvent", "malloc"],
	$shalltearSocketEvent: (id, kind, code, bytes) => {
		const length = bytes?.length ?? 0;
		let address = 0;
		if (length > 0) {
			address = _malloc(length);
			new Uint8Array(wasmMemory.buffer, address, length).set(bytes);
		}
		_ShalltearWebSocketEvent(id, kind, code, address, length);
	},

	ShalltearHostSocketOpen__proxy: "sync",
	ShalltearHostSocketOpen__deps: ["$shalltearSockets", "$shalltearSocketKinds", "$shalltearSocketEvent", "$UTF8ToString"],
	ShalltearHostSocketOpen: (id, url, protocols) => {
		const kinds = shalltearSocketKinds;
		const offered = UTF8ToString(protocols).split(",").map((name) => name.trim()).filter((name) => name.length > 0);
		let socket = null;
		try {
			socket = new WebSocket(UTF8ToString(url), offered);
		} catch {
			shalltearSocketEvent(id, kinds.failed, 0, null);
			return;
		}
		socket.binaryType = "arraybuffer";
		const entry = { socket, failed: false, tooBig: false };
		shalltearSockets[id] = entry;
		socket.onopen = () => shalltearSocketEvent(id, kinds.opened, 0, new TextEncoder().encode(socket.protocol));
		socket.onmessage = (event) => {
			const text = typeof event.data === "string";
			const bytes = text ? new TextEncoder().encode(event.data) : new Uint8Array(event.data);
			if (bytes.length > kinds.maxMessage) {
				entry.tooBig = true;
				socket.close(1009);
				return;
			}
			shalltearSocketEvent(id, text ? kinds.text : kinds.bytes, 0, bytes);
		};
		socket.onerror = () => {
			entry.failed = true;
		};
		socket.onclose = (event) => {
			delete shalltearSockets[id];
			if (entry.tooBig) {
				shalltearSocketEvent(id, kinds.failed, 1009, null);
			} else if (entry.failed || event.code === 1006) {
				shalltearSocketEvent(id, kinds.failed, event.code, null);
			} else {
				shalltearSocketEvent(id, kinds.closed, event.code, new TextEncoder().encode(event.reason));
			}
		};
	},

	ShalltearHostSocketSend__proxy: "async",
	ShalltearHostSocketSend__deps: ["$shalltearSockets", "free"],
	ShalltearHostSocketSend: (id, bytes, length, text) => {
		const socket = shalltearSockets[id]?.socket;
		if (socket?.readyState === WebSocket.OPEN) {
			const copy = new Uint8Array(wasmMemory.buffer, bytes, length).slice();
			socket.send(text ? new TextDecoder().decode(copy) : copy);
		}
		_free(bytes);
	},

	ShalltearHostSocketClose__proxy: "async",
	ShalltearHostSocketClose__deps: ["$shalltearSockets", "$UTF8ToString", "free"],
	ShalltearHostSocketClose: (id, code, reason) => {
		const text = reason ? UTF8ToString(reason) : "";
		if (reason) {
			_free(reason);
		}
		const socket = shalltearSockets[id]?.socket;
		if (!socket) {
			return;
		}
		try {
			socket.close(code, text);
		} catch {
			// a code outside 1000 + 3000-4999 refused by browser
			socket.close();
		}
	},
});
