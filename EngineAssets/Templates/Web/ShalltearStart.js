"use strict";
(async () => {
	const start = document.currentScript;
	const content = {};
	const families = (start.dataset.families ?? "").split(" ").filter((family) => family);
	let name = "Content.slpak";
	if (families.length > 0) {
		const features = (await navigator.gpu?.requestAdapter().catch(() => null))?.features;
		const wanted = features?.has("texture-compression-bc") ? "Desktop" : features?.has("texture-compression-astc") ? "Mobile" : families[0];
		name = `Content.${families.includes(wanted) ? wanted : families[0]}.slpak`;
	}
	const response = await fetch(`Data/${name}`).catch(() => null);
	if (response?.ok) {
		const blob = await response.blob();
		content["Data/Content.slpak"] = { url: URL.createObjectURL(blob), size: blob.size };
	}
	const module = document.createElement("script");
	module.src = start.dataset.module;
	module.onload = () => ShalltearModule({ canvas: document.getElementById("canvas"), shalltearContent: content });
	document.body.appendChild(module);
})();
