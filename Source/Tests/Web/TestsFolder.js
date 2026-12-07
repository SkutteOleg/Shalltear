Module["thisProgram"] = "/shalltear/bin/ShalltearTests.wasm";
Module["preRun"] = [].concat(Module["preRun"] || [], () => {
	FS.mkdirTree("/shalltear/bin");
	FS.chdir("/shalltear/bin");
});
