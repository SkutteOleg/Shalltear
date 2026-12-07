{
	const recorded = [];
	for (const name of ["error", "warn", "info", "debug", "log"]) {
		const write = console[name];
		console[name] = (...parts) => {
			recorded.push(`${name} ${parts.join(" ")}`);
			if (recorded.length > 64) {
				recorded.shift();
			}
			write.apply(console, parts);
		};
	}
	Module["shalltearConsole"] = recorded;
}
