#!/usr/bin/env python3
"""Runs an Android tree's test binary on a device or on an emulator it starts, over adb
"""

import argparse
import json
import os
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
ANDROID_DIR = ROOT_DIR / "External" / "Prebuilt" / "android"
VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "AndroidVersions.json"
HOST_IS_WINDOWS = os.name == "nt"
EXE = ".exe" if HOST_IS_WINDOWS else ""

DEVICE_ROOT = "/data/local/tmp/shalltear"
TEST_BINARY = "ShalltearTests"
# found by tests walking up from bin
CHECKOUT_PATHS = ("LICENSE.txt", "README.md", "CMakePresets.json", "CMakeLists.txt", "THIRD-PARTY-NOTICES.txt",
				  "THIRD-PARTY-NOTICES-Runtime.txt", "CMake", "EngineAssets", "Samples", "Scripts", "Source",
				  "External/Submodules/ufbx/data")
# adb finds emulators on these console ports only
EMULATOR_PORTS = range(5554, 5586, 2)
BOOT_TIMEOUT = 600
BOOT_POLL_SECONDS = 2
STOP_TIMEOUT = 60
AVD_NAME = "ShalltearTests"
FETCH_HINT = "python Scripts/fetch_prebuilt.py --android --android-test --accept-android-sdk-license"


class RunError(Exception):
	pass


class Tools:

	def __init__(self, adb, emulator, sdk_root):
		self.adb = list(adb)
		self.emulator = list(emulator)
		self.sdk_root = Path(sdk_root)

	def run_adb(self, arguments, serial=None, timeout=120):
		command = self.adb + (["-s", serial] if serial else []) + list(arguments)
		try:
			result = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
		except subprocess.TimeoutExpired:
			return 124, ""
		return result.returncode, result.stdout + result.stderr


def checkout_tools():
	adb = ANDROID_DIR / "platform-tools" / ("adb" + EXE)
	emulator = ANDROID_DIR / "emulator" / ("emulator" + EXE)
	return Tools([str(adb)], [str(emulator)], ANDROID_DIR)


def list_devices(tools):
	code, output = tools.run_adb(["devices"])
	if code != 0:
		raise RunError(f"adb devices failed ({code}):\n{output.strip()}")
	devices = {}
	listing = False
	for line in output.splitlines():
		if line.startswith("List of devices attached"):
			listing = True
			continue
		parts = line.split()
		if listing and len(parts) >= 2:
			devices[parts[0]] = parts[1]
	return devices


def port_free(port):
	with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
		try:
			probe.bind(("127.0.0.1", port))
		except OSError:
			return False
	return True


def pick_port(devices, free=None):
	free = free or port_free
	for port in EMULATOR_PORTS:
		if f"emulator-{port}" not in devices and free(port) and free(port + 1):
			return port
	raise RunError(f"no free emulator port in {EMULATOR_PORTS.start}-{EMULATOR_PORTS.stop - 1}. Stop an emulator (adb devices lists them)")


def pick_image(versions, page_size):
	for image in versions.get("test", {}).get("systemImages", []):
		if image["pageSize"] == page_size:
			return image
	raise RunError(f"{VERSIONS_PATH.name} has no emulator image with {page_size} B pages. Run python Scripts/update_android_versions.py")


def write_avd(home, image, ram_mb, gpu):
	avd = Path(home) / (AVD_NAME + ".avd")
	avd.mkdir(parents=True, exist_ok=True)
	sysdir = "/".join(image["path"].split(";")[1:]) + "/"
	config = {
		"avd.ini.encoding": "UTF-8",
		"abi.type": image["abi"],
		"hw.cpu.arch": "x86_64" if image["abi"] == "x86_64" else "arm64",
		"hw.cpu.ncore": "4",
		"hw.ramSize": str(ram_mb),
		"disk.dataPartition.size": "8G",
		"hw.gpu.enabled": "no" if gpu == "off" else "yes",
		"hw.gpu.mode": gpu,
		"hw.lcd.width": "1080",
		"hw.lcd.height": "2400",
		"hw.lcd.density": "420",
		"hw.keyboard": "yes",
		"image.sysdir.1": "system-images/" + sysdir,
		"tag.id": image["tag"],
		"PlayStore.enabled": "false",
	}
	(avd / "config.ini").write_text("".join(f"{key}={value}\n" for key, value in config.items()), encoding="utf-8")
	(Path(home) / (AVD_NAME + ".ini")).write_text(
		f"avd.ini.encoding=UTF-8\npath={avd}\ntarget=android-{image['api']}\n", encoding="utf-8")


def start_emulator(tools, home, port, log, gpu):
	environment = dict(os.environ, ANDROID_AVD_HOME=str(home), ANDROID_HOME=str(tools.sdk_root), ANDROID_SDK_ROOT=str(tools.sdk_root))
	command = tools.emulator + ["-avd", AVD_NAME, "-port", str(port), "-no-window", "-no-audio", "-no-boot-anim",
								"-no-snapshot", "-gpu", gpu]
	flags = subprocess.CREATE_NO_WINDOW if HOST_IS_WINDOWS else 0
	return subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, env=environment, creationflags=flags)


def tail(path, count=20):
	try:
		lines = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
	except OSError:
		return ""
	return "\n".join(lines[-count:])


def wait_for_boot(tools, serial, process, log_path, timeout=BOOT_TIMEOUT):
	deadline = time.monotonic() + timeout
	while time.monotonic() < deadline:
		if process.poll() is not None:
			raise RunError(f"{serial} exited ({process.returncode}) before it booted. Last lines:\n{tail(log_path)}")
		code, output = tools.run_adb(["shell", "getprop", "sys.boot_completed"], serial, timeout=30)
		if code == 0 and output.strip() == "1":
			return
		time.sleep(BOOT_POLL_SECONDS)
	raise RunError(f"{serial} didn't finish booting in {timeout} s. Last lines:\n{tail(log_path)}")


def kill_tree(process):
	if HOST_IS_WINDOWS:
		subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], capture_output=True)
	else:
		process.kill()


def stop_emulator(tools, serial, process, timeout=STOP_TIMEOUT):
	if process.poll() is not None:
		return
	tools.run_adb(["emu", "kill"], serial, timeout=30)
	try:
		process.wait(timeout=timeout)
	except subprocess.TimeoutExpired:
		kill_tree(process)
		process.wait(timeout=timeout)


def require_device(devices, serial):
	state = devices.get(serial)
	if state is None:
		listed = ", ".join(f"{name} {devices[name]}" for name in sorted(devices)) or "no device"
		raise RunError(f"device '{serial}' isn't connected (adb devices lists {listed}). Plug it in + allow USB debugging (or pass --emulator)")
	if state == "unauthorized":
		raise RunError(f"device '{serial}' hasn't authorized this computer. Accept the prompt on the device")
	if state != "device":
		raise RunError(f"device '{serial}' is {state}. Reconnect it (or pass --emulator)")


def push_files(tools, serial, tree, checkout=ROOT_DIR, say=print):
	code, output = tools.run_adb(["shell", f"mkdir -p {DEVICE_ROOT}"], serial)
	if code != 0:
		raise RunError(f"couldn't make {DEVICE_ROOT} on {serial}:\n{output.strip()}")
	pushes = [(Path(tree) / "bin", DEVICE_ROOT)]
	for relative in CHECKOUT_PATHS:
		local = Path(checkout) / relative
		if local.exists():
			parent = "/".join([DEVICE_ROOT] + relative.split("/")[:-1])
			pushes.append((local, parent))
	for local, remote in pushes:
		tools.run_adb(["shell", f"mkdir -p {remote}"], serial)
		start = time.monotonic()
		code, output = tools.run_adb(["push", "--sync", str(local), remote], serial, timeout=1800)
		if code != 0:
			raise RunError(f"couldn't push {local} to {serial}:{remote}:\n{output.strip()}")
		say(f"  pushed {local.name} in {time.monotonic() - start:.0f} s")
	tools.run_adb(["shell", f"chmod 755 {DEVICE_ROOT}/bin/{TEST_BINARY}"], serial)


def device_command(arguments):
	quoted = " ".join(shlex.quote(argument) for argument in [f"./{TEST_BINARY}"] + list(arguments))
	scratch = f"{DEVICE_ROOT}/tmp"
	return f"cd {DEVICE_ROOT}/bin && rm -rf {scratch} && mkdir -p {scratch} && TMPDIR={scratch} {quoted}"


def run_tests(tools, serial, arguments, timeout, out, say=print):
	command = tools.adb + ["-s", serial, "shell", device_command(arguments)]
	process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
							   errors="replace", bufsize=1)
	expired = threading.Event()
	finished = threading.Event()

	def watchdog():
		if not finished.wait(timeout):
			expired.set()
			tools.run_adb(["shell", f"pkill -f {TEST_BINARY}"], serial, timeout=30)
			process.kill()

	threading.Thread(target=watchdog, daemon=True).start()
	with process.stdout:
		for line in process.stdout:
			say(line.rstrip("\n"))
			if out:
				out.write(line)
	code = process.wait()
	finished.set()
	if expired.is_set():
		raise RunError(f"{TEST_BINARY} ran past {timeout} s on {serial} (stopped)")
	return code


def run(args, tools, say=print):
	binary = Path(args.tree) / "bin" / TEST_BINARY
	if not binary.is_file():
		raise RunError(f"{binary} was not found. Run cmake --build {args.tree}")
	if not args.serial and not args.emulator:
		raise RunError("no device chosen. Pass --serial <serial> (adb devices lists them) or --emulator")

	code, output = tools.run_adb(["start-server"])
	if code != 0:
		raise RunError(f"adb start-server failed ({code}):\n{output.strip()}")
	devices = list_devices(tools)

	process = None
	home = None
	serial = args.serial
	log_file = None
	try:
		if args.emulator:
			versions = json.loads(Path(args.versions).read_text(encoding="utf-8"))
			image = pick_image(versions, args.page_size * 1024)
			port = pick_port(devices)
			serial = f"emulator-{port}"
			home = Path(tempfile.mkdtemp(prefix="shalltear-avd-"))
			write_avd(home, image, args.memory, args.gpu)
			log_path = home / "emulator.log"
			log_file = open(log_path, "w", encoding="utf-8")
			say(f"starting {serial} with {image['path']}")
			start = time.monotonic()
			process = start_emulator(tools, home, port, log_file, args.gpu)
			wait_for_boot(tools, serial, process, log_path, args.boot_timeout)
			say(f"  {serial} booted in {time.monotonic() - start:.0f} s")
		else:
			require_device(devices, serial)

		_, page = tools.run_adb(["shell", "getconf", "PAGE_SIZE"], serial)
		_, abi = tools.run_adb(["shell", "getprop", "ro.product.cpu.abi"], serial)
		say(f"{serial}: {abi.strip()}, {page.strip()} B pages")
		push_files(tools, serial, args.tree, say=say)

		arguments = ([f"--gtest_filter={args.filter}"] if args.filter else []) + list(args.rest)
		out = open(args.log, "w", encoding="utf-8") if args.log else None
		try:
			return run_tests(tools, serial, arguments, args.timeout, out, say)
		finally:
			if out:
				out.close()
	finally:
		if process is not None:
			stop_emulator(tools, serial, process)
		if log_file is not None:
			log_file.close()
		if home is not None:
			shutil.rmtree(home, ignore_errors=True)


def main():
	# test names/messages have UTF-8 a piped Windows console can't encode
	sys.stdout.reconfigure(encoding="utf-8", errors="replace")
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("tree", help="Android build tree with bin/ShalltearTests")
	parser.add_argument("--serial", help="device to use (adb devices lists them)")
	parser.add_argument("--emulator", action="store_true", help="start the test emulator under a scratch AVD folder (stopped at the end)")
	parser.add_argument("--page-size", type=int, choices=(4, 16), default=4, help="KB pages of the emulator image")
	parser.add_argument("--memory", type=int, default=2048, help="MB of emulator RAM")
	parser.add_argument("--gpu", default="swiftshader_indirect", help="emulator GPU mode (off when nothing draws)")
	parser.add_argument("--filter", help="gtest filter")
	parser.add_argument("--log", help="also write the output to this file")
	parser.add_argument("--timeout", type=int, default=4 * 3600, help="seconds before the run is stopped")
	parser.add_argument("--boot-timeout", type=int, default=BOOT_TIMEOUT, help="seconds the emulator may take to boot")
	parser.add_argument("--versions", default=str(VERSIONS_PATH), help=argparse.SUPPRESS)
	arguments = sys.argv[1:]
	split = arguments.index("--") if "--" in arguments else len(arguments)
	args = parser.parse_args(arguments[:split])
	args.rest = arguments[split + 1:]

	tools = checkout_tools()
	missing = [path for path in (tools.adb[0], tools.emulator[0] if args.emulator else None) if path and not Path(path).is_file()]
	if missing:
		print(f"Error: {missing[0]} was not found. Run {FETCH_HINT}")
		return 1
	try:
		return run(args, tools)
	except RunError as error:
		print(f"Error: {error}")
		return 1


if __name__ == "__main__":
	sys.exit(main())
