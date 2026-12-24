(async () => {
	if (new URLSearchParams(location.search).get("reload") === "1") {
		return;
	}
	const steps = await (await fetch("/test/session.json", { cache: "no-store" })).json();
	const canvas = () => document.querySelector("#canvas");
	const field = () => {
		const active = document.activeElement;
		return active && (active.tagName === "INPUT" || active.tagName === "TEXTAREA") ? active : null;
	};
	let posted = Promise.resolve();
	const post = (text) => {
		posted = posted.then(() => fetch("/log", { method: "POST", body: text }).catch(() => {}));
	};
	const watch = (id) => {
		const element = document.getElementById(id);
		if (!element) {
			return;
		}
		let shown = !element.hidden;
		post(`[session] ${id} ${shown ? "shown" : "hidden"}`);
		new MutationObserver((records) => {
			for (const record of records) {
				if (record.type === "childList") {
					post(`[session] ${id} text ${[...record.addedNodes].map((node) => node.textContent).join("")}`);
				} else if (shown === element.hidden) {
					shown = !element.hidden;
					post(`[session] ${id} ${shown ? "shown" : "hidden"}`);
				}
			}
		}).observe(element, { attributes: true, attributeFilter: ["hidden"], childList: true, subtree: true });
	};
	for (const step of steps) {
		await new Promise((done) => setTimeout(done, step.after ?? 0));
		for (const id of step.watch ?? []) {
			watch(id);
		}
		if (step.click) {
			const rect = canvas().getBoundingClientRect();
			const center = step.from !== "top-left";
			const clientX = rect.left + (center ? rect.width / 2 : 0) + step.click[0];
			const clientY = rect.top + (center ? rect.height / 2 : 0) + step.click[1];
			canvas().dispatchEvent(new PointerEvent("pointermove", { pointerType: "mouse", pointerId: 1, clientX, clientY, bubbles: true }));
			for (const type of ["pointerdown", "pointerup"]) {
				const down = type === "pointerdown";
				canvas().dispatchEvent(new PointerEvent(type, {
					pointerType: "mouse", pointerId: 1, clientX, clientY, button: 0, buttons: down ? 1 : 0, pressure: down ? 0.5 : 0, bubbles: true,
				}));
			}
		}
		if (step.press) {
			document.querySelector(step.press)?.click();
		}
		if (step.type !== undefined) {
			const target = field();
			if (target) {
				target.value = step.type;
				target.setSelectionRange(step.type.length, step.type.length);
				target.dispatchEvent(new InputEvent("input", { inputType: "insertText", bubbles: true }));
			}
		}
		if (step.key) {
			const target = field() ?? canvas();
			for (const type of ["keydown", "keyup"]) {
				target.dispatchEvent(new KeyboardEvent(type, { key: step.key, code: step.key, bubbles: true, cancelable: true }));
			}
		}
	}
})();
