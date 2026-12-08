addToLibrary({
	// CoreLib passes both void() (ThreadPool) and void(void*) (TimerQueue) to emscripten_async_call;
	// invoking via the JS table wrapper tolerates the extra ignored argument without a Wasm call_indirect trap
	ShalltearCSharpInvokeAsync__sig: "vpp",
	ShalltearCSharpInvokeAsync__deps: ["$getWasmTableEntry"],
	ShalltearCSharpInvokeAsync: (func, arg) => {
		{{{ makeDynCall("vp", "func") }}}(arg);
	},
});
