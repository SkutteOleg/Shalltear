addToLibrary({
	ShalltearHostExecutablePath__proxy: "sync",
	ShalltearHostExecutablePath__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostExecutablePath: (buffer, capacity) => {
		stringToUTF8(thisProgram, buffer, capacity);
		return lengthBytesUTF8(thisProgram);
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
});
