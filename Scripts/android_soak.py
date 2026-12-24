#!/usr/bin/env python3
"""Soaks a game installed on an Android device through adb. Per cycle: home + back, a rotation, display resizes, a memory trim.
Then the log is read for errors and the game's memory compared at start and end
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
ANDROID_DIR = ROOT_DIR / "External" / "Prebuilt" / "android"
EXE = ".exe" if os.name == "nt" else ""
FETCH_HINT = "python Scripts/fetch_prebuilt.py --android"

DEFAULT_ACTIVITY = "dev.shalltear.player.PlayerActivity"
ENGINE_TAGS = ("Shalltear",)
CRASH_TAGS = ("AndroidRuntime", "DEBUG", "libc")
ANR_MARK = "ANR in "
SETTLE_SECONDS = 1.5
# game should also run on an emulator without a GPU
SOAK_FRAMES = 10_000_000
RESIZE_SIZES = ((1080, 1920), (900, 1600), (1600, 900))
DEFAULT_GROWTH_PERCENT = 15.0
GROWTH_FLOOR_KB = 16 * 1024


class SoakError(Exception):
	pass


class Adb:

	def __init__(self, adb, serial):
		self.adb = list(adb)
		self.serial = serial

	def run(self, arguments, timeout):
		try:
			result = subprocess.run(self.adb + ["-s", self.serial] + list(arguments), capture_output=True, text=True,
									encoding="utf-8", errors="replace", timeout=timeout)
		except subprocess.TimeoutExpired:
			return 124, ""
		return result.returncode, result.stdout + result.stderr

	def shell(self, command, timeout=60):
		return self.run(["shell", command], timeout)

	def logcat(self, arguments, timeout=120):
		return self.run(["logcat"] + list(arguments), timeout)


def cycle_steps(cycle, package, activity):
	width, height = RESIZE_SIZES[cycle % len(RESIZE_SIZES)]
	return [
		("home", "input keyevent KEYCODE_HOME"),
		("back to the game", f"am start -n {package}/{activity}"),
		(f"rotation {cycle % 4 * 90}", f"settings put system user_rotation {cycle % 4}"),
		(f"display {width}x{height}", f"wm size {width}x{height}"),
		("display reset", "wm size reset"),
		("memory trim", f"am send-trim-memory {package} RUNNING_CRITICAL"),
	]


def setup_steps():
	return [("fixed rotation", "settings put system accelerometer_rotation 0")]


def restore_steps():
	return [
		("display reset", "wm size reset"),
		("rotation 0", "settings put system user_rotation 0"),
		("auto rotation", "settings put system accelerometer_rotation 1"),
	]


def parse_pss_kb(meminfo):
	for line in meminfo.splitlines():
		parts = line.split()
		if len(parts) >= 3 and parts[0] == "TOTAL" and parts[1] == "PSS:" and parts[2].isdigit():
			return int(parts[2])
		if len(parts) >= 2 and parts[0] == "TOTAL" and parts[1].isdigit():
			return int(parts[1])
	return None


def error_lines(log):
	found = []
	for line in log.splitlines():
		if ANR_MARK in line:
			found.append(line)
			continue
		head, separator, _ = line.partition(": ")
		if not separator or "/" not in head:
			continue
		level, tag = head.split("/", 1)
		if level.strip() in ("E", "F") and tag.strip() in ENGINE_TAGS + CRASH_TAGS:
			found.append(line)
	return found


def memory_flat(start_kb, end_kb, growth_percent=DEFAULT_GROWTH_PERCENT):
	return end_kb <= start_kb + max(start_kb * growth_percent / 100.0, GROWTH_FLOOR_KB)


def sample_pss(adb, package):
	code, output = adb.shell(f"dumpsys meminfo {package}")
	pss = parse_pss_kb(output) if code == 0 else None
	if pss is None:
		raise SoakError(f"no memory figures for {package} (is it running?):\n{output.strip()[:400]}")
	return pss


def running(adb, package):
	code, output = adb.shell(f"pidof {package}")
	return code == 0 and bool(output.strip())


def run_steps(adb, steps, settle, sleep):
	for _, command in steps:
		code, output = adb.shell(command)
		if code != 0:
			raise SoakError(f"'{command}' failed ({code}): {output.strip()[:400]}")
		sleep(settle)


def soak(adb, package, activity, cycles, say=print, settle=SETTLE_SECONDS, sleep=time.sleep, growth_percent=DEFAULT_GROWTH_PERCENT,
		 log_path=None):
	if not running(adb, package):
		code, output = adb.shell(f"am start -W -n {package}/{activity} --es args '--frames {SOAK_FRAMES}'", timeout=120)
		if code != 0 or "Error" in output:
			raise SoakError(f"couldn't start {package}/{activity}: {output.strip()[:400]}")
		sleep(settle * 2)
	adb.logcat(["-c"])
	run_steps(adb, setup_steps(), settle, sleep)
	start_kb = sample_pss(adb, package)
	say(f"{package}: {start_kb} KB at the start")
	began = time.monotonic()
	try:
		for cycle in range(cycles):
			run_steps(adb, cycle_steps(cycle, package, activity), settle, sleep)
			if not running(adb, package):
				raise SoakError(f"{package} is gone after cycle {cycle + 1}")
			if (cycle + 1) % 10 == 0 or cycle + 1 == cycles:
				say(f"  cycle {cycle + 1}/{cycles} ({time.monotonic() - began:.0f} s)")
	finally:
		run_steps(adb, restore_steps(), 0, sleep)
	sleep(settle * 2)
	end_kb = sample_pss(adb, package)
	_, log = adb.logcat(["-d", "-v", "tag"])
	if log_path:
		Path(log_path).write_text(log, encoding="utf-8")
	errors = error_lines(log)
	flat = memory_flat(start_kb, end_kb, growth_percent)
	say(f"{package}: {end_kb} KB at the end ({end_kb - start_kb:+d} KB), {len(errors)} error line(s) in {cycles} cycle(s)")
	for line in errors[:20]:
		say(f"  {line}")
	if not flat:
		say(f"memory grew more than {growth_percent:g}% and {GROWTH_FLOOR_KB // 1024} MB")
	return 0 if not errors and flat else 1


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("serial", help="device to use (adb devices lists them)")
	parser.add_argument("cycles", type=int, help="cycles of home/back, rotation, resizes + a trim")
	parser.add_argument("--package", required=True, help="application id of the installed game")
	parser.add_argument("--activity", default=DEFAULT_ACTIVITY, help="activity class to start")
	parser.add_argument("--growth", type=float, default=DEFAULT_GROWTH_PERCENT, help="memory growth in percent still counted as flat")
	parser.add_argument("--log", help="write the whole log to this file")
	args = parser.parse_args()
	if args.cycles <= 0:
		print("Error: cycles must be above 0")
		return 1
	adb = ANDROID_DIR / "platform-tools" / ("adb" + EXE)
	if not adb.is_file():
		print(f"Error: {adb} was not found. Run {FETCH_HINT}")
		return 1
	try:
		return soak(Adb([str(adb)], args.serial), args.package, args.activity, args.cycles, growth_percent=args.growth, log_path=args.log)
	except SoakError as error:
		print(f"Error: {error}")
		return 1


if __name__ == "__main__":
	sys.exit(main())
