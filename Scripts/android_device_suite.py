#!/usr/bin/env python3
"""Runs the Android device suite on 1 device (or on a test emulator started for the run). Steps: Release suite + test package
through android_run.py -> mobile sample built and run with --frames -> soak over it -> 1 report with each count and time
"""

import argparse
import contextlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import android_run

ROOT_DIR = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = ROOT_DIR / "Scripts"
SAMPLE_DIR = ROOT_DIR / "Samples" / "TouchPlayground"
SAMPLE_PACKAGE = "dev.shalltear.touchplayground"
ANDROID_DIR = ROOT_DIR / "External" / "Prebuilt" / "android"
EXE = ".exe" if os.name == "nt" else ""
FETCH_HINT = "python Scripts/fetch_prebuilt.py --android"

TREES = {"arm64-v8a": "build-android-arm64-static-release", "x86_64": "build-android-x64-static-release"}
PROFILES = {"arm64-v8a": "Phone", "x86_64": "Emulator"}
SAMPLE_PARTS = ("Assets", "BuildProfiles", "Source", "Android")
SAMPLE_FILES = ("Project.ini", "ProjectSettings.ini", "CMakeLists.txt", "CMakePresets.json")

RAN = re.compile(r"\[==========\] (\d+) tests? from \d+ test suites? ran")
PASSED = re.compile(r"\[  PASSED  \] (\d+) tests?")
FAILED = re.compile(r"\[  FAILED  \] (\d+) tests?, listed below")
SKIPPED = re.compile(r"\[  SKIPPED \] (\d+) tests?, listed below")
GAME_EXIT = re.compile(r"the game on '[^']*' exited with code (-?\d+)")


class SuiteError(Exception):
	pass


def gtest_counts(text):
	def last(pattern):
		found = pattern.findall(text)
		return int(found[-1]) if found else 0

	return {"ran": last(RAN), "passed": last(PASSED), "failed": last(FAILED), "skipped": last(SKIPPED)}


def describe_counts(step):
	counts = step.get("counts")
	if counts:
		return f"{counts['passed']} passed, {counts['failed']} failed, {counts['skipped']} skipped of {counts['ran']}"
	return step.get("detail", "")


def adb_path():
	return ANDROID_DIR / "platform-tools" / ("adb" + EXE)


def device_property(serial, name, run=subprocess.run):
	result = run([str(adb_path()), "-s", serial, "shell", "getprop", name], capture_output=True, text=True, timeout=60)
	return result.stdout.strip() if result.returncode == 0 else ""


def run_step(name, command, log_path, timeout, cwd=ROOT_DIR, run=subprocess.run, clock=time.monotonic):
	start = clock()
	try:
		result = run(command, cwd=str(cwd), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
		output = (result.stdout or "") + (result.stderr or "")
		code = result.returncode
	except subprocess.TimeoutExpired as expired:
		output = (expired.stdout or "") if isinstance(expired.stdout, str) else ""
		output += f"\n{name} ran past {timeout} s and was stopped\n"
		code = -1
	seconds = clock() - start
	Path(log_path).write_text(output, encoding="utf-8")
	return {"name": name, "exit": code, "seconds": seconds, "log": str(log_path), "output": output}


def copy_sample(destination):
	destination = Path(destination)
	for part in SAMPLE_PARTS:
		shutil.copytree(SAMPLE_DIR / part, destination / part)
	for file in SAMPLE_FILES:
		shutil.copyfile(SAMPLE_DIR / file, destination / file)
	return destination


def sample_command(editor, project, profile, serial, frames):
	# a fresh copy has no index/module (both made by the build)
	return [str(editor), "--project", str(project), "--index", "--compile", "--build", profile, "--run", serial, "--frames", str(frames)]


def write_report(path, device, steps, commit):
	lines = [f"# Android device suite: {device['model']} ({device['serial']})", "",
			 f"Android {device['release']} (API {device['api']}), {device['abi']}, engine {commit}", "",
			 "| Step | Result | Counts | Seconds |", "| --- | --- | --- | --- |"]
	for step in steps:
		result = "passed" if step["exit"] == 0 else f"FAILED (exit {step['exit']})"
		lines.append(f"| {step['name']} | {result} | {describe_counts(step)} | {step['seconds']:.0f} |")
	lines += ["", "Logs:"] + [f"- {step['name']}: {step['log']}" for step in steps] + [""]
	Path(path).write_text("\n".join(lines), encoding="utf-8")
	return "\n".join(lines)


def engine_commit(run=subprocess.run):
	result = run(["git", "-C", str(ROOT_DIR), "rev-parse", "--short=12", "HEAD"], capture_output=True, text=True)
	return result.stdout.strip() or "unknown"


def run_suite(args, serial, step=run_step, prop=device_property, call=subprocess.run):
	device = {"serial": serial, "model": prop(serial, "ro.product.model") or "unknown device",
			  "release": prop(serial, "ro.build.version.release"), "api": prop(serial, "ro.build.version.sdk"),
			  "abi": prop(serial, "ro.product.cpu.abi")}
	if device["abi"] not in TREES:
		print(f"Error: '{serial}' answered no ABI of the engine (got '{device['abi']}'). Is it connected? (adb devices)")
		return 1
	tree = Path(args.tree) if args.tree else ROOT_DIR / TREES[device["abi"]]
	if not (tree / "bin" / "ShalltearTests").is_file():
		print(f"Error: {tree} has no bin/ShalltearTests. Build it: cmake --build --preset {tree.name.removeprefix('build-')}")
		return 1
	editor = Path(args.editor).resolve()
	if not editor.is_file():
		print(f"Error: {editor} was not found. Pass a shared tree's editor with --editor")
		return 1
	out = Path(args.out)
	out.mkdir(parents=True, exist_ok=True)
	runner = [sys.executable, str(SCRIPTS_DIR / "android_run.py"), str(tree), "--serial", serial]
	steps = []
	print(f"Release suite on {device['model']} ({serial})")
	steps.append(step("Release suite", runner, out / "suite.log", args.timeout))
	print("test package")
	steps.append(step("test package", runner + ["--package"], out / "package.log", args.timeout))
	for done in steps:
		done["counts"] = gtest_counts(done["output"])

	with tempfile.TemporaryDirectory(prefix="shalltear-suite-") as work:
		project = copy_sample(Path(work) / "TouchPlayground")
		call([str(adb_path()), "-s", serial, "uninstall", SAMPLE_PACKAGE], capture_output=True, timeout=120)
		profile = PROFILES[device["abi"]]
		print(f"the sample ({profile}, {args.frames} frames)")
		sample = step(f"sample ({profile})", sample_command(editor, project, profile, serial, args.frames), out / "sample.log", args.timeout)
		exits = GAME_EXIT.findall(sample["output"])
		sample["detail"] = f"the game exited with code {exits[-1]}" if exits else "the game didn't run"
		steps.append(sample)
		if args.soak_cycles > 0:
			print(f"soak ({args.soak_cycles} cycles)")
			soak = step("soak", [sys.executable, str(SCRIPTS_DIR / "android_soak.py"), serial, str(args.soak_cycles), "--package", SAMPLE_PACKAGE],
						out / "soak.log", args.timeout)
			soak["detail"] = soak["output"].strip().splitlines()[-1] if soak["output"].strip() else ""
			steps.append(soak)

	print(write_report(out / "report.md", device, steps, engine_commit()))
	return 0 if all(done["exit"] == 0 for done in steps) else 1


def running_emulator(boot_timeout, tools=None, versions_path=android_run.VERSIONS_PATH):
	tools = tools or android_run.checkout_tools()
	if not Path(tools.emulator[0]).is_file():
		raise android_run.RunError(f"{tools.emulator[0]} was not found. Run {android_run.FETCH_HINT}")
	code, output = tools.run_adb(["start-server"])
	if code != 0:
		raise android_run.RunError(f"adb start-server failed ({code}):\n{output.strip()}")
	versions = json.loads(Path(versions_path).read_text(encoding="utf-8"))
	return android_run.running_emulator(tools, versions, android_run.list_devices(tools), boot_timeout=boot_timeout)


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("serial", nargs="?", help="device to use (adb devices lists them)")
	parser.add_argument("--emulator", action="store_true", help="start the test emulator under a scratch AVD folder for the run (stopped at the end)")
	parser.add_argument("--tree", help="Android build tree (the Release tree of the device's ABI if omitted)")
	parser.add_argument("--editor", default=str(ROOT_DIR / "build" / "bin" / ("Shalltear" + EXE)),
						help="editor building the sample, from a shared tree (a static one links no package into a module)")
	parser.add_argument("--frames", type=int, default=600, help="frames the sample runs")
	parser.add_argument("--soak-cycles", type=int, default=10, help="cycles of the soak (0 to leave it out)")
	parser.add_argument("--out", default=str(ROOT_DIR / "build-android-suite"), help="folder for the logs and the report")
	parser.add_argument("--timeout", type=int, default=4 * 3600, help="seconds each step may run")
	parser.add_argument("--boot-timeout", type=int, default=android_run.BOOT_TIMEOUT, help="seconds the emulator may take to boot")
	args = parser.parse_args()

	if bool(args.serial) == args.emulator:
		print("Error: no device chosen. Pass its serial (adb devices lists them) or --emulator")
		return 1
	if not adb_path().is_file():
		print(f"Error: {adb_path()} was not found. Run {FETCH_HINT}")
		return 1
	try:
		with contextlib.ExitStack() as stack:
			serial = args.serial or stack.enter_context(running_emulator(args.boot_timeout))
			return run_suite(args, serial)
	except android_run.RunError as error:
		print(f"Error: {error}")
		return 1


if __name__ == "__main__":
	sys.exit(main())
