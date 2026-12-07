addToLibrary({
	ShalltearHostExecutablePath__proxy: "sync",
	ShalltearHostExecutablePath__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostExecutablePath: (buffer, capacity) => {
		stringToUTF8(thisProgram, buffer, capacity);
		return lengthBytesUTF8(thisProgram);
	},
});
