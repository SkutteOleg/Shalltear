"use strict";
(async () => {
	const loader = document.currentScript;
	const config = loader.dataset;
	const folder = new URL(".", loader.src);
	const ELEMENTS = ["shalltear-progress", "shalltear-error", "shalltear-not-supported", "shalltear-ended"];
	const RELOADED = "shalltear-isolation-reload";
	const STORE = "shalltear-content";
	const STALL_MILLISECONDS = 20000;

	function show(id, text) {
		for (const name of ELEMENTS) {
			const element = document.getElementById(name);
			if (element) {
				element.hidden = name !== id;
			}
		}
		for (const slot of document.getElementById(id)?.querySelectorAll("[data-shalltear-text]") ?? []) {
			slot.textContent = text;
		}
	}

	const forwarding = new URLSearchParams(location.search).get("log") === "1";
	function report(path, text) {
		if (forwarding) {
			fetch(path, { method: "POST", body: text }).catch(() => {});
		}
	}

	function unsupported(message) {
		show("shalltear-not-supported", message);
		report("/abort", message);
	}

	function refuse(what) {
		unsupported(`This browser can't run the game (${what} is missing). Use ${config.floor} (or newer).`);
	}

	function retry(message) {
		show("shalltear-error", message);
		report("/log", message);
		for (const button of document.querySelectorAll("#shalltear-error [data-shalltear-retry]")) {
			button.hidden = false;
			button.onclick = () => location.reload();
		}
	}

	if (!self.crossOriginIsolated) {
		if (config.isolation === "1" && navigator.serviceWorker && !sessionStorage.getItem(RELOADED)) {
			try {
				await navigator.serviceWorker.register("isolation.js");
				await navigator.serviceWorker.ready;
				sessionStorage.setItem(RELOADED, "1");
				location.reload();
				return;
			} catch (error) {
				console.warn(`the isolation worker didn't start (${error})`);
			}
		}
		unsupported(
			"This page isn't cross-origin isolated. The server must send the Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy headers.");
		return;
	}
	sessionStorage.removeItem(RELOADED);

	if (!navigator.gpu) {
		refuse("WebGPU");
		return;
	}
	const adapter = await navigator.gpu.requestAdapter().catch(() => null);
	if (!adapter) {
		refuse("a WebGPU adapter");
		return;
	}
	if (typeof WebAssembly.Suspending !== "function") {
		refuse("WebAssembly stack switching");
		return;
	}

	const families = (config.families ?? "").split(" ").filter((family) => family);
	let packageName = "Content.slpak";
	if (families.length > 0) {
		const readable = families.filter((family) => adapter.features.has(family === "Mobile" ? "texture-compression-astc" : "texture-compression-bc"));
		if (readable.length === 0) {
			unsupported("This device's GPU can't read the game's texture formats.");
			return;
		}
		packageName = `Content.${readable[0]}.slpak`;
	}

	const files = new Map((config.files ?? "").split(" ").filter((entry) => entry).map((entry) => {
		const [name, size, hash] = entry.split(":");
		return [name, { size: Number(size), hash }];
	}));
	const packageFile = files.get(packageName);
	// Cache Storage keys only, never fetched
	const storedFolder = new URL("../content/", folder).href;
	const storedKey = `${storedFolder}${packageFile.hash}/${packageName}`;
	const caching = config.caching === "1" && "caches" in self;

	async function prune(cache, kept) {
		for (const request of await cache.keys()) {
			if (request.url.startsWith(storedFolder) && request.url !== kept) {
				await cache.delete(request);
			}
		}
	}

	async function readStored() {
		try {
			const cache = await caches.open(STORE);
			const response = await cache.match(storedKey);
			const blob = response ? await response.blob() : null;
			if (blob?.size === packageFile.size) {
				return blob;
			}
			if (blob) {
				await cache.delete(storedKey);
			}
		} catch (error) {
			console.info(`couldn't read stored content (${error})`);
		}
		return null;
	}

	async function store(blob) {
		try {
			const cache = await caches.open(STORE);
			await prune(cache, storedKey);
			await cache.put(storedKey, new Response(blob));
		} catch (error) {
			console.info(`couldn't store content (${error})`);
		}
	}

	async function forgetStored() {
		try {
			if (await caches.has(STORE)) {
				await prune(await caches.open(STORE), null);
			}
		} catch (error) {
			console.info(`couldn't remove stored content (${error})`);
		}
	}

	let failed = false;
	let expected = 0;
	let received = 0;
	let open = 0;
	let stall = 0;
	function watch() {
		clearTimeout(stall);
		if (!failed && open > 0) {
			stall = setTimeout(() => retry("The download stalled."), STALL_MILLISECONDS);
		}
	}

	function fail(message) {
		failed = true;
		clearTimeout(stall);
		retry(message);
	}

	function download(name) {
		open += 1;
		expected += files.get(name).size;
		return fetch(new URL(name, folder)).then((response) => {
			watch();
			return response;
		}, () => null);
	}

	function counted(response) {
		const progress = new TransformStream({
			transform(chunk, controller) {
				received += chunk.byteLength;
				if (!failed) {
					show("shalltear-progress", expected > 0 ? `${Math.min(100, Math.floor((100 * received) / expected))}%` : "");
				}
				watch();
				controller.enqueue(chunk);
			},
			flush() {
				open -= 1;
				watch();
			},
		});
		return response.body.pipeThrough(progress);
	}

	if (!caching && "caches" in self) {
		forgetStored();
	}
	const lookup = caching ? readStored() : null;
	const moduleDownload = download(`${config.module}.wasm`);
	watch();
	const stored = await lookup;
	const [moduleResponse, contentResponse] = await Promise.all([moduleDownload, stored ? null : download(packageName)]);
	for (const response of stored ? [moduleResponse] : [moduleResponse, contentResponse]) {
		if (!response?.ok) {
			fail(`The download failed (${response ? response.status : "no answer"}).`);
			return;
		}
	}
	const type = moduleResponse.headers.get("Content-Type") ?? "";
	if (!type.startsWith("application/wasm")) {
		console.info(`the server sent ${config.module}.wasm as '${type}' (streaming compile needs application/wasm)`);
	}
	let compiled;
	let blob;
	try {
		[compiled, blob] = await Promise.all([
			WebAssembly.compileStreaming(new Response(counted(moduleResponse), { headers: { "Content-Type": "application/wasm" } })),
			stored ?? new Response(counted(contentResponse)).blob(),
		]);
	} catch (error) {
		fail(`The download failed (${error}).`);
		return;
	}
	if (blob.size !== packageFile.size) {
		fail(`The download failed (${blob.size} of ${packageFile.size} B).`);
		return;
	}
	if (caching && !stored && !/no-store/i.test(contentResponse.headers.get("Cache-Control") ?? "")) {
		store(blob);
	}

	const content = { "Data/Content.slpak": { url: URL.createObjectURL(blob), size: blob.size } };
	const script = document.createElement("script");
	script.src = new URL(`${config.module}.js`, folder).href;
	script.onload = () => ShalltearModule({
		canvas: document.getElementById("canvas"),
		shalltearContent: content,
		instantiateWasm(imports, receive) {
			WebAssembly.instantiate(compiled, imports).then((instance) => receive(instance, compiled),
				(error) => show("shalltear-error", `The game's module didn't start (${error}).`));
			return {};
		},
	});
	script.onerror = () => retry("The download failed (the game's script).");
	document.body.appendChild(script);
})();
