addToLibrary({
	ShalltearHostAudioWanted__proxy: "sync",
	ShalltearHostAudioWanted__deps: ["$emscriptenGetAudioObject"],
	ShalltearHostAudioWanted: (context, wanted) => Module["shalltearPage"]?.setAudio(emscriptenGetAudioObject(context), wanted !== 0),
});
