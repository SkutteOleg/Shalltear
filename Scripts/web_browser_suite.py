#!/usr/bin/env python3
"""Runs the web browser suite in each browser given. Steps: Release suite through web_run.py -> each sample built for its Web
profile (once) -> each built folder run with --frames -> TouchPlayground's scripted session (a name typed + saved -> a reload
reading it) -> 1 report with each count and time. A page stopped by the loader for a missing WebGPU adapter is skipped (with its session)
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = ROOT_DIR / "Scripts"
SAMPLES_DIR = ROOT_DIR / "Samples"
SESSION_SAMPLE = "TouchPlayground"
SAMPLES = (SESSION_SAMPLE, "CoinCollector", "TerrainIsland")
SAMPLE_DIR = SAMPLES_DIR / SESSION_SAMPLE
SESSION = SCRIPTS_DIR / "web_browser_session.json"
EXE = ".exe" if os.name == "nt" else ""
PROFILE = "Web"

RAN = re.compile(r": ran (\d+), passed (\d+), skipped (\d+), failed (\d+)")
WELCOME = "welcome back, Ada"
NO_ADAPTER = "page stopped: This browser can't run the game (a WebGPU adapter is missing)."


def suite_counts(text):
	found = RAN.findall(text)
	if not found:
		return {}
	ran, passed, skipped, failed = (int(value) for value in found[-1])
	return {"ran": ran, "passed": passed, "skipped": skipped, "failed": failed}


def describe(step):
	counts = step.get("counts")
	if counts:
		return f"{counts['passed']} passed, {counts['failed']} failed, {counts['skipped']} skipped of {counts['ran']}"
	return step.get("detail", "")


def run_step(name, command, log_path, timeout, cwd=ROOT_DIR, run=subprocess.run, clock=time.monotonic, env=None):
	start = clock()
	try:
		result = run(command, cwd=str(cwd), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, env=env)
		output = (result.stdout or "") + (result.stderr or "")
		code = result.returncode
	except subprocess.TimeoutExpired as expired:
		output = (expired.stdout or "") if isinstance(expired.stdout, str) else ""
		output += f"\n{name} ran past {timeout} s and was stopped\n"
		code = -1
	seconds = clock() - start
	Path(log_path).write_text(output, encoding="utf-8")
	return {"name": name, "exit": code, "seconds": seconds, "log": str(log_path), "output": output}


def copy_sample(name, destination):
	return Path(shutil.copytree(SAMPLES_DIR / name, Path(destination), ignore=shutil.ignore_patterns("Library", "Builds", ".assets.db")))


def build_command(editor, project):
	# a fresh copy has no index/module (both made by the build)
	return [str(editor), "--project", str(project), "--index", "--compile", "--build", PROFILE]


def runner_command(target, browser, arguments=(), session=None, reload=False):
	command = [sys.executable, str(SCRIPTS_DIR / "web_run.py"), str(target), "--browser", browser]
	if arguments:
		command.append("--args=" + " ".join(arguments))
	if session:
		command += ["--session", str(session)]
	if reload:
		command.append("--reload")
	return command


def write_report(path, browsers, steps, commit):
	lines = [f"# Web browser suite: {', '.join(browsers)}", "", f"engine {commit}", "",
			 "| Step | Result | Counts | Seconds |", "| --- | --- | --- | --- |"]
	for step in steps:
		result = "skipped" if step.get("skipped") else "passed" if step["exit"] == 0 else f"FAILED (exit {step['exit']})"
		lines.append(f"| {step['name']} | {result} | {describe(step)} | {step['seconds']:.0f} |")
	lines += ["", "Logs:"] + [f"- {step['name']}: {step['log']}" for step in steps] + [""]
	Path(path).write_text("\n".join(lines), encoding="utf-8")
	return "\n".join(lines)


def engine_commit(run=subprocess.run):
	result = run(["git", "-C", str(ROOT_DIR), "rev-parse", "--short=12", "HEAD"], capture_output=True, text=True)
	return result.stdout.strip() or "unknown"


def run_sample(name, browsers, editor, work, out, args, step):
	steps = []
	project = copy_sample(name, Path(work) / name)
	print(f"{name} ({PROFILE})")
	built = step(f"{name} build ({PROFILE})", build_command(editor, project), out / f"{name}-build.log", args.timeout)
	folder = project / "Builds" / PROFILE
	built["detail"] = f"page folder at {folder}" if (folder / "index.html").is_file() else "no page folder was written"
	if not (folder / "index.html").is_file() and built["exit"] == 0:
		built["exit"] = 1
	steps.append(built)
	if built["exit"] != 0:
		return steps
	for browser in browsers:
		print(f"{name} in {browser} ({args.frames} frames)")
		page = step(f"{name} ({browser})", runner_command(folder, browser, ["--frames", str(args.frames)]), out / f"{name}-{browser}.log",
					args.timeout)
		steps.append(page)
		if NO_ADAPTER in page["output"]:
			page["skipped"] = True
			page["detail"] = "the browser has no WebGPU adapter"
			continue
		if name != SESSION_SAMPLE:
			continue
		print(f"the scripted session in {browser}")
		session = step(f"session ({browser})", runner_command(folder, browser, ["--frames", str(args.frames)], SESSION, True),
					   out / f"session-{browser}.log", args.timeout)
		read = WELCOME in session["output"]
		session["detail"] = "the reload read the saved name" if read else "the reload didn't read the saved name"
		if session["exit"] == 0 and not read:
			session["exit"] = 1
		steps.append(session)
	return steps


def run_suite(args, step=run_step):
	browsers = [name.strip() for name in args.browser.split(",") if name.strip()]
	tree = Path(args.tree)
	if not (tree / "bin" / "ShalltearTests.js").is_file():
		print(f"Error: {tree} has no bin/ShalltearTests.js. Build it: cmake --build --preset {tree.name.removeprefix('build-')}")
		return 1
	editor = Path(args.editor).resolve()
	if not editor.is_file():
		print(f"Error: {editor} was not found. Pass a desktop tree's editor with --editor")
		return 1
	out = Path(args.out)
	out.mkdir(parents=True, exist_ok=True)
	steps = []
	for browser in browsers:
		print(f"Release suite in {browser}")
		suite = step(f"Release suite ({browser})", runner_command(tree, browser), out / f"suite-{browser}.log", args.timeout)
		suite["counts"] = suite_counts(suite["output"])
		steps.append(suite)

	with tempfile.TemporaryDirectory(prefix="shalltear-web-suite-") as work:
		for name in SAMPLES:
			steps += run_sample(name, browsers, editor, work, out, args, step)

	print(write_report(out / "report.md", browsers, steps, engine_commit()))
	return 0 if all(done["exit"] == 0 or done.get("skipped") for done in steps) else 1


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--browser", default="cft", help="browsers to run, comma separated (web_run.py's names)")
	parser.add_argument("--tree", default=str(ROOT_DIR / "build-web-static-release"), help="web build tree with the suite")
	default_editor = (
		ROOT_DIR / "build-macos-release" / "bin" / "Shalltear.app" / "Contents" / "MacOS" / "Shalltear"
		if sys.platform == "darwin" else
		ROOT_DIR / "build" / "bin" / ("Shalltear" + EXE)
	)
	parser.add_argument("--editor", default=str(default_editor), help="the editor building the samples")
	parser.add_argument("--frames", type=int, default=3000, help="frames each sample runs (the session needs ~15 s)")
	parser.add_argument("--out", default=str(ROOT_DIR / "build-web-suite"), help="folder for the logs and the report")
	parser.add_argument("--timeout", type=int, default=3600, help="seconds each step may run")
	return run_suite(parser.parse_args())


if __name__ == "__main__":
	sys.exit(main())
