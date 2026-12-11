#!/usr/bin/env python3
"""Runs an Android tree's test binary on a device or on an emulator it starts, over adb (--package: as an app)
"""

import argparse
import contextlib
import json
import os
import platform
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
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

PACKAGE_NAME = "dev.shalltear.tests"
PACKAGE_LIBRARY = "ShalltearTests"
PACKAGE_ACTIVITY = "dev.shalltear.player.PlayerActivity"
PACKAGE_TAG = "ShalltearTests"
PACKAGE_FILTER = ("AndroidContentTest.*:AndroidProcessTest.*:AndroidWindowTest.*:AndroidInputTest.*:AndroidLifecycleTest.*:"
				  "AndroidInsetsTest.*:AndroidSensorTest.*:AndroidPermissionTest.*:AndroidTLSTest.*:AndroidDexTest.*:AndroidPacingTest.*:"
				  "NetworkHTTPFixture.*:NetworkTLSFixture.*:NetworkTLSIdentityTest.*:AndroidFontFallbackTest.*")
PACKAGE_POLL_SECONDS = 2
PACKAGE_EXIT_GRACE = 5
CRASH_TAGS = ("AndroidRuntime", "DEBUG", "libc")
EXIT_MARK = "game exited with code "
# must match AndroidContentTest.cpp (names/sizes/bytes)
FIXTURE_FOLDER = "AndroidContentTest"
FIXTURE_STORED_SIZE = 70001
FIXTURE_COMPRESSED_SIZE = 65536
# staged into app's files/checkout, found there by Checkout::Root
CHECKOUT_FILES = (
	"LICENSE.txt",
	"CMakePresets.json",
	"Source/Tests/Fixtures/Network/localhost.p12",
	"Source/Tests/Fixtures/Network/ca-first.p12",
)
CHECKOUT_ROOT = Path(__file__).resolve().parent.parent
CHECKOUT_STAGE = "/data/local/tmp/shalltear-checkout"
MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="dev.shalltear.tests">
	<uses-permission android:name="android.permission.INTERNET" />
	<uses-permission android:name="android.permission.VIBRATE" />
	<application android:label="Shalltear Tests" android:hasCode="true" android:extractNativeLibs="false"
		android:enableOnBackInvokedCallback="true" android:usesCleartextTraffic="true">
		<activity android:name="dev.shalltear.player.PlayerActivity" android:exported="true"
			android:configChanges="mcc|mnc|locale|touchscreen|keyboard|keyboardHidden|navigation|screenLayout|fontScale|uiMode|orientation|density|screenSize|smallestScreenSize|layoutDirection|colorMode">
			<intent-filter>
				<action android:name="android.intent.action.MAIN" />
				<category android:name="android.intent.category.LAUNCHER" />
			</intent-filter>
		</activity>
	</application>
</manifest>
"""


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


def host_emulator_abi():
	return "arm64-v8a" if platform.machine().lower() in ("arm64", "aarch64") else "x86_64"


def pick_image(versions, page_size, abi=None):
	images = [image for image in versions.get("test", {}).get("systemImages", []) if image["pageSize"] == page_size]
	wanted = abi or host_emulator_abi()
	for image in images:
		if image.get("abi") == wanted:
			return image
	if images:
		return images[0]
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


@contextlib.contextmanager
def running_emulator(tools, versions, devices, page_size=4, memory=2048, gpu="swiftshader_indirect", boot_timeout=BOOT_TIMEOUT, say=print):
	image = pick_image(versions, page_size * 1024)
	port = pick_port(devices)
	serial = f"emulator-{port}"
	home = Path(tempfile.mkdtemp(prefix="shalltear-avd-"))
	try:
		write_avd(home, image, memory, gpu)
		log_path = home / "emulator.log"
		with open(log_path, "w", encoding="utf-8") as log_file:
			say(f"starting {serial} with {image['path']}")
			start = time.monotonic()
			process = start_emulator(tools, home, port, log_file, gpu)
			try:
				wait_for_boot(tools, serial, process, log_path, boot_timeout)
				say(f"  {serial} booted in {time.monotonic() - start:.0f} s")
				yield serial
			finally:
				stop_emulator(tools, serial, process)
	finally:
		shutil.rmtree(home, ignore_errors=True)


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


def fixture_bytes(size):
	return bytes(((index * 2654435761) & 0xFFFFFFFF) >> 24 for index in range(size))


class PackageTools:

	def __init__(self, android_dir, versions):
		build_tools = Path(android_dir) / "build-tools" / versions["buildTools"]["version"]
		jdk = Path(android_dir) / "jdk" / versions["jdk"]["version"] / "bin"
		self.aapt2 = build_tools / ("aapt2" + EXE)
		self.zipalign = build_tools / ("zipalign" + EXE)
		self.apksigner = build_tools / "lib" / "apksigner.jar"
		self.android_jar = Path(android_dir) / "platforms" / f"android-{versions['platform']['api']}" / "android.jar"
		self.java = jdk / ("java" + EXE)
		self.keytool = jdk / ("keytool" + EXE)
		self.min_api = versions["minAPI"]
		self.target_api = versions["targetAPI"]

	def missing(self):
		return [path for path in (self.aapt2, self.zipalign, self.apksigner, self.android_jar, self.java, self.keytool) if not path.is_file()]


def tree_abi(tree):
	cache = Path(tree) / "CMakeCache.txt"
	try:
		lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
	except OSError:
		lines = []
	for line in lines:
		if line.startswith("SHALLTEAR_ANDROID_ABI:"):
			return line.split("=", 1)[1].strip()
	raise RunError(f"{cache} has no SHALLTEAR_ANDROID_ABI. Configure the tree with an Android preset")


def run_tool(command, what):
	result = subprocess.run([str(part) for part in command], capture_output=True, text=True)
	if result.returncode != 0:
		raise RunError(f"{what} failed ({result.returncode}):\n{(result.stdout + result.stderr).strip()}")


def build_package(tree, tools, work, say=print, network_dex=True):
	library = Path(tree) / "bin" / f"lib{PACKAGE_LIBRARY}.so"
	dex = Path(tree) / "bin" / "Android" / "classes.dex"
	network = Path(tree) / "bin" / "Android" / "Network.dex"
	for path in (library, dex):
		if not path.is_file():
			raise RunError(f"{path} was not found. Run cmake --build {tree}")
	abi = tree_abi(tree)
	work = Path(work)
	manifest = work / "AndroidManifest.xml"
	manifest.write_text(MANIFEST, encoding="utf-8")
	linked = work / "linked.apk"
	run_tool([tools.aapt2, "link", "-o", linked, "-I", tools.android_jar, "--manifest", manifest, "--debug-mode",
			  "--min-sdk-version", tools.min_api, "--target-sdk-version", tools.target_api], "aapt2 link")
	with zipfile.ZipFile(linked, "a") as archive:
		archive.write(dex, "classes.dex", zipfile.ZIP_STORED)
		if network_dex and network.is_file():
			archive.write(network, "classes2.dex", zipfile.ZIP_STORED)
		archive.write(library, f"lib/{abi}/lib{PACKAGE_LIBRARY}.so", zipfile.ZIP_STORED)
		archive.writestr(f"assets/{FIXTURE_FOLDER}/Stored.bin", fixture_bytes(FIXTURE_STORED_SIZE), zipfile.ZIP_STORED)
		archive.writestr(f"assets/{FIXTURE_FOLDER}/Compressed.bin", bytes(FIXTURE_COMPRESSED_SIZE), zipfile.ZIP_DEFLATED)
	aligned = work / "aligned.apk"
	run_tool([tools.zipalign, "-f", "-P", "16", "4", linked, aligned], "zipalign")
	keystore = work / "debug.keystore"
	run_tool([tools.keytool, "-genkeypair", "-keystore", keystore, "-storepass", "android", "-keypass", "android",
			  "-alias", "androiddebugkey", "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
			  "-dname", "CN=Android Debug,O=Android,C=US"], "keytool")
	signed = work / "tests.apk"
	run_tool([tools.java, "-jar", tools.apksigner, "sign", "--ks", keystore, "--ks-pass", "pass:android", "--key-pass", "pass:android",
			  "--ks-key-alias", "androiddebugkey", "--out", signed, aligned], "apksigner sign")
	say(f"  packaged {signed.name} ({signed.stat().st_size} B, {abi})")
	return signed


def stage_checkout(tools, serial, root=CHECKOUT_ROOT, files=CHECKOUT_FILES):
	# exec-in drops input tails -> push, then copy as the app
	for relative in files:
		source = Path(root) / relative
		if not source.is_file():
			raise RunError(f"{source} was not found")
		staged = f"{CHECKOUT_STAGE}/{relative}"
		target = f"files/checkout/{relative}"
		code, output = tools.run_adb(["push", str(source), staged], serial, timeout=300)
		if code != 0:
			raise RunError(f"couldn't push {relative} to {serial}:\n{output.strip()}")
		tools.run_adb(["exec-out", "run-as", PACKAGE_NAME, "mkdir", "-p", target.rsplit("/", 1)[0]], serial)
		tools.run_adb(["exec-out", "run-as", PACKAGE_NAME, "cp", staged, target], serial)
		_, written = tools.run_adb(["exec-out", "run-as", PACKAGE_NAME, "stat", "-c", "%s", target], serial)
		if written.strip() != str(source.stat().st_size):
			raise RunError(f"couldn't copy {relative} ({source.stat().st_size} B) into {PACKAGE_NAME} on {serial}:\n"
						   f"{written.strip() or '(no answer)'}")
	tools.run_adb(["shell", "rm", "-rf", CHECKOUT_STAGE], serial)


def start_command(arguments):
	extras = ["--es", "lib", PACKAGE_LIBRARY] + (["--es", "args", " ".join(arguments)] if arguments else [])
	return " ".join(["am", "start", "-n", f"{PACKAGE_NAME}/{PACKAGE_ACTIVITY}"] + [shlex.quote(extra) for extra in extras])


def parse_tag_line(line):
	head, separator, message = line.partition(": ")
	if not separator or "/" not in head:
		return "", line
	return head.split("/", 1)[1].strip(), message


def read_package_log(tools, serial, timeout, out, say=print, poll=PACKAGE_POLL_SECONDS, grace=PACKAGE_EXIT_GRACE):
	command = tools.adb + ["-s", serial, "logcat", "-v", "tag", "-s", f"{PACKAGE_TAG}:V", "Shalltear:V"] + [f"{tag}:E" for tag in CRASH_TAGS]
	process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
							   errors="replace", bufsize=1)
	ended = {}
	finished = threading.Event()

	def watch():
		deadline = time.monotonic() + timeout
		seen = False
		gone = None
		while not finished.wait(poll):
			code, output = tools.run_adb(["shell", f"pidof {PACKAGE_NAME}"], serial, timeout=30)
			if code == 0 and output.strip():
				seen = True
				gone = None
			elif seen and gone is None:
				gone = time.monotonic()
			if gone is not None and time.monotonic() - gone > grace:
				ended["gone"] = True
				break
			if time.monotonic() > deadline:
				ended["expired"] = True
				tools.run_adb(["shell", f"am force-stop {PACKAGE_NAME}"], serial, timeout=30)
				break
		process.kill()

	watcher = threading.Thread(target=watch, daemon=True)
	watcher.start()
	crash = []
	code = None
	with process.stdout:
		for line in process.stdout:
			line = line.rstrip("\n")
			if out:
				out.write(line + "\n")
			tag, message = parse_tag_line(line)
			if tag == PACKAGE_TAG:
				say(message)
			elif tag in CRASH_TAGS:
				crash.append(line)
				say(line)
			elif tag == "Shalltear" and EXIT_MARK in message:
				code = int(message.split(EXIT_MARK, 1)[1].split()[0])
				break
	finished.set()
	process.kill()
	process.wait()
	watcher.join()
	if code is not None:
		return code
	if ended.get("expired"):
		raise RunError(f"the test package ran past {timeout} s on {serial} (stopped)")
	last = "\n".join(crash[-20:]) or "(none)"
	raise RunError(f"the test package ended on {serial} without an exit code (crashed?). Last crash lines:\n{last}")


def run_package(tools, package_tools, serial, tree, arguments, timeout, out, say=print, network_dex=True):
	work = Path(tempfile.mkdtemp(prefix="shalltear-package-"))
	try:
		apk = build_package(tree, package_tools, work, say, network_dex)
		tools.run_adb(["uninstall", PACKAGE_NAME], serial)
		code, output = tools.run_adb(["install", str(apk)], serial, timeout=900)
		if code != 0 or "Success" not in output:
			raise RunError(f"couldn't install {apk.name} on {serial}:\n{output.strip()}")
		stage_checkout(tools, serial)
		tools.run_adb(["logcat", "-c"], serial)
		code, output = tools.run_adb(["shell", start_command(arguments)], serial)
		if code != 0 or "Error" in output:
			raise RunError(f"couldn't start {PACKAGE_NAME} on {serial}:\n{output.strip()}")
		return read_package_log(tools, serial, timeout, out, say)
	finally:
		tools.run_adb(["uninstall", PACKAGE_NAME], serial)
		shutil.rmtree(work, ignore_errors=True)


def run(args, tools, say=print, package_tools=None):
	binary = Path(args.tree) / "bin" / (f"lib{PACKAGE_LIBRARY}.so" if args.package else TEST_BINARY)
	if not binary.is_file():
		raise RunError(f"{binary} was not found. Run cmake --build {args.tree}")
	if not args.serial and not args.emulator:
		raise RunError("no device chosen. Pass --serial <serial> (adb devices lists them) or --emulator")

	code, output = tools.run_adb(["start-server"])
	if code != 0:
		raise RunError(f"adb start-server failed ({code}):\n{output.strip()}")
	devices = list_devices(tools)

	serial = args.serial
	with contextlib.ExitStack() as stack:
		if args.emulator:
			versions = json.loads(Path(args.versions).read_text(encoding="utf-8"))
			serial = stack.enter_context(running_emulator(tools, versions, devices, args.page_size, args.memory, args.gpu, args.boot_timeout, say))
		else:
			require_device(devices, serial)

		_, page = tools.run_adb(["shell", "getconf", "PAGE_SIZE"], serial)
		_, abi = tools.run_adb(["shell", "getprop", "ro.product.cpu.abi"], serial)
		say(f"{serial}: {abi.strip()}, {page.strip()} B pages")
		test_filter = args.filter or (PACKAGE_FILTER if args.package else None)
		arguments = ([f"--gtest_filter={test_filter}"] if test_filter else []) + list(args.rest)
		out = open(args.log, "w", encoding="utf-8") if args.log else None
		try:
			if args.package:
				return run_package(tools, package_tools, serial, args.tree, arguments, args.timeout, out, say, not args.no_network_dex)
			push_files(tools, serial, args.tree, say=say)
			return run_tests(tools, serial, arguments, args.timeout, out, say)
		finally:
			if out:
				out.close()


def main():
	# test names/messages have UTF-8 a piped Windows console can't encode
	sys.stdout.reconfigure(encoding="utf-8", errors="replace")
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("tree", help="Android build tree with bin/ShalltearTests")
	parser.add_argument("--serial", help="device to use (adb devices lists them)")
	parser.add_argument("--emulator", action="store_true", help="start the test emulator under a scratch AVD folder (stopped at the end)")
	parser.add_argument("--package", action="store_true",
						help=f"run bin/lib{PACKAGE_LIBRARY}.so as an app with fixture assets (default filter {PACKAGE_FILTER})")
	parser.add_argument("--page-size", type=int, choices=(4, 16), default=4, help="KB pages of the emulator image")
	parser.add_argument("--memory", type=int, default=2048, help="MB of emulator RAM")
	parser.add_argument("--gpu", default="swiftshader_indirect", help="emulator GPU mode (off when nothing draws)")
	parser.add_argument("--filter", help="gtest filter")
	parser.add_argument("--no-network-dex", action="store_true", help="package without Network.dex (AndroidDexTest's case)")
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
	package_tools = None
	if args.package:
		package_tools = PackageTools(ANDROID_DIR, json.loads(Path(args.versions).read_text(encoding="utf-8")))
		missing += package_tools.missing()
	if missing:
		print(f"Error: {missing[0]} was not found. Run {FETCH_HINT}")
		return 1
	try:
		return run(args, tools, package_tools=package_tools)
	except RunError as error:
		print(f"Error: {error}")
		return 1


if __name__ == "__main__":
	sys.exit(main())
