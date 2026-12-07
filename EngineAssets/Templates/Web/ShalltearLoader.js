"use strict";
(async () => {
	const loader = document.currentScript;
	const config = loader.dataset;
	const folder = new URL(".", loader.src);
	const ELEMENTS = ["shalltear-progress", "shalltear-error", "shalltear-not-supported", "shalltear-ended"];
	const RELOADED = "shalltear-isolation-reload";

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

	let expected = 0;
	let received = 0;
	function counted(response) {
		const progress = new TransformStream({
			transform(chunk, controller) {
				received += chunk.byteLength;
				show("shalltear-progress", expected > 0 ? `${Math.min(100, Math.floor((100 * received) / expected))}%` : "");
				controller.enqueue(chunk);
			},
		});
		return response.body.pipeThrough(progress);
	}

	const [moduleResponse, contentResponse] = await Promise.all([fetch(new URL(`${config.module}.wasm`, folder)),
		fetch(new URL(packageName, folder))].map((request) => request.catch(() => null)));
	for (const response of [moduleResponse, contentResponse]) {
		if (!response?.ok) {
			retry(`The download failed (${response ? response.status : "no answer"}).`);
			return;
		}
		expected += Number(response.headers.get("Content-Length") ?? 0);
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
			new Response(counted(contentResponse)).blob(),
		]);
	} catch (error) {
		retry(`The download failed (${error}).`);
		return;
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
