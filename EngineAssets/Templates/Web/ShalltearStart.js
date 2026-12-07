"use strict";
(async () => {
	const start = document.currentScript;
	const content = {};
	const response = await fetch("Data/Content.slpak").catch(() => null);
	if (response?.ok) {
		const blob = await response.blob();
		content["Data/Content.slpak"] = { url: URL.createObjectURL(blob), size: blob.size };
	}
	const module = document.createElement("script");
	module.src = start.dataset.module;
	module.onload = () => ShalltearModule({ canvas: document.getElementById("canvas"), shalltearContent: content });
	document.body.appendChild(module);
})();
