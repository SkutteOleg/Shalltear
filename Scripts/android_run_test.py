import argparse
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

import android_run

STAND_IN_ADB = r'''
import json
import sys
from pathlib import Path

here = Path(__file__).parent
state = json.loads((here / "state.json").read_text(encoding="utf-8"))
arguments = sys.argv[1:]
with open(here / "calls.log", "a", encoding="utf-8") as calls:
	calls.write(" ".join(arguments) + "\n")
serial = None
if arguments[:1] == ["-s"]:
	serial = arguments[1]
	arguments = arguments[2:]
if arguments == ["start-server"]:
	sys.exit(0)
if arguments == ["devices"]:
	print("List of devices attached")
	for name, kind in state["devices"].items():
		print(f"{name}\t{kind}")
	print()
	sys.exit(0)
if arguments == ["emu", "kill"]:
	(here / f"killed-{serial}").write_text("killed", encoding="utf-8")
	sys.exit(0)
if arguments[:3] == ["shell", "getprop", "sys.boot_completed"]:
	answers = state["boot"]
	print(answers.pop(0) if len(answers) > 1 else answers[0])
	(here / "state.json").write_text(json.dumps(state), encoding="utf-8")
	sys.exit(0)
if arguments[:2] == ["shell", "getconf"]:
	print(state.get("page", "4096"))
	sys.exit(0)
if arguments[:2] == ["shell", "getprop"]:
	print("x86_64")
	sys.exit(0)
if arguments and arguments[0] == "push":
	if arguments[-1].startswith("/data/local/tmp/shalltear-checkout/"):
		state.setdefault("pushed", {})[arguments[-1]] = Path(arguments[-2]).stat().st_size
		(here / "state.json").write_text(json.dumps(state), encoding="utf-8")
	sys.exit(0)
if arguments[:1] == ["install"]:
	print(state.get("install", "Success"))
	sys.exit(0)
if arguments[:1] == ["uninstall"]:
	print("Success")
	sys.exit(0)
if arguments[:2] == ["logcat", "-c"]:
	sys.exit(0)
if arguments[:1] == ["logcat"]:
	for line in state.get("logcat", []):
		print(line, flush=True)
	sys.exit(0)
if arguments[:4] == ["exec-out", "run-as", "dev.shalltear.tests", "cp"]:
	if not state.get("staging_fails"):
		state.setdefault("staged", {})[arguments[5]] = state["pushed"][arguments[4]]
		(here / "state.json").write_text(json.dumps(state), encoding="utf-8")
	sys.exit(0)
if arguments[:3] == ["exec-out", "run-as", "dev.shalltear.tests"] and arguments[3] == "stat":
	size = state.get("staged", {}).get(arguments[-1])
	print(size if size is not None else f"stat: '{arguments[-1]}': No such file or directory")
	sys.exit(0)
if arguments[:1] == ["shell"] and arguments[-1].startswith("pidof "):
	print(state.get("pid", ""))
	sys.exit(0)
if arguments[:1] == ["shell"] and arguments[-1].startswith("am start "):
	print("Starting: Intent { cmp=dev.shalltear.tests/dev.shalltear.player.PlayerActivity }")
	sys.exit(0)
if arguments and arguments[0] == "shell" and "ShalltearTests" in arguments[-1] and "pkill" not in arguments[-1]:
	print("[==========] 1 test from 1 test suite ran.")
	sys.exit(state["exit"])
sys.exit(0)
'''

STAND_IN_EMULATOR = r'''
import json
import os
import sys
import time
from pathlib import Path

here = Path(__file__).parent
arguments = sys.argv[1:]
port = arguments[arguments.index("-port") + 1]
home = Path(os.environ["ANDROID_AVD_HOME"])
config = (home / "ShalltearTests.avd" / "config.ini").read_text(encoding="utf-8")
(here / "emulator.json").write_text(json.dumps({"arguments": arguments, "home": str(home), "config": config,
	"sdk": os.environ.get("ANDROID_HOME")}), encoding="utf-8")
print("emulator: starting", flush=True)
if (here / "crash").exists():
	print("emulator: FATAL | no accelerator", flush=True)
	sys.exit(1)
for _ in range(2400):
	if (here / f"killed-emulator-{port}").exists():
		sys.exit(0)
	time.sleep(0.05)
sys.exit(2)
'''


class AndroidRunTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.tools_dir = self.root / "tools"
		self.tools_dir.mkdir()
		(self.tools_dir / "adb.py").write_text(STAND_IN_ADB, encoding="utf-8")
		(self.tools_dir / "emulator.py").write_text(STAND_IN_EMULATOR, encoding="utf-8")
		self.tree = self.root / "build-android-x64-static-release"
		(self.tree / "bin").mkdir(parents=True)
		(self.tree / "bin" / "ShalltearTests").write_bytes(b"\x7fELF")
		self.versions = self.root / "AndroidVersions.json"
		self.versions.write_text(json.dumps({"test": {"systemImages": [
			{"path": "system-images;android-33;aosp_atd;x86_64", "api": 33, "tag": "aosp_atd", "abi": "x86_64", "pageSize": 4096},
			{"path": "system-images;android-36;google_apis_ps16k;x86_64", "api": 36, "tag": "google_apis_ps16k", "abi": "x86_64", "pageSize": 16384},
		]}}), encoding="utf-8")
		self.tools = android_run.Tools([sys.executable, str(self.tools_dir / "adb.py")],
									   [sys.executable, str(self.tools_dir / "emulator.py")], self.root / "sdk")
		self.write_state()
		for patch in (mock.patch.object(android_run, "port_free", lambda port: True),
					  mock.patch.object(android_run, "BOOT_POLL_SECONDS", 0.01)):
			patch.start()
			self.addCleanup(patch.stop)

	def write_state(self, devices=None, boot=None, exit_code=0, **extra):
		state = {"devices": devices or {}, "boot": boot or ["1"], "exit": exit_code}
		state.update(extra)
		(self.tools_dir / "state.json").write_text(json.dumps(state), encoding="utf-8")

	def calls(self):
		path = self.tools_dir / "calls.log"
		return path.read_text(encoding="utf-8").splitlines() if path.exists() else []

	def args(self, **overrides):
		values = {"tree": str(self.tree), "serial": None, "emulator": False, "package": False, "page_size": 4, "memory": 2048,
				  "gpu": "swiftshader_indirect", "filter": None, "log": None, "no_network_dex": False,
				  "timeout": 120, "boot_timeout": 60, "versions": str(self.versions), "rest": []}
		values.update(overrides)
		return argparse.Namespace(**values)

	def run_quietly(self, args):
		with contextlib.redirect_stdout(io.StringIO()):
			return android_run.run(args, self.tools, say=lambda text: None)

	def test_boot_wait_polls_until_complete(self):
		self.write_state(boot=["", "0", "1"])
		self.assertEqual(self.run_quietly(self.args(emulator=True)), 0)
		polls = [call for call in self.calls() if call.endswith("getprop sys.boot_completed")]
		self.assertEqual(len(polls), 3)
		self.assertTrue(all(call.startswith("-s emulator-5554 ") for call in polls))

	def test_exit_code_is_the_binarys(self):
		self.write_state(devices={"0123456789": "device"}, exit_code=3)
		self.assertEqual(self.run_quietly(self.args(serial="0123456789")), 3)

	def test_foreign_emulator_is_left_running(self):
		self.write_state(devices={"emulator-5554": "device"})
		self.assertEqual(self.run_quietly(self.args(emulator=True)), 0)
		self.assertTrue((self.tools_dir / "killed-emulator-5556").exists())
		self.assertFalse((self.tools_dir / "killed-emulator-5554").exists())
		self.assertFalse([call for call in self.calls() if call.startswith("-s emulator-5554")])
		self.assertNotIn("kill-server", " ".join(self.calls()))

	def test_missing_device_is_an_error_with_the_fix(self):
		self.write_state(devices={"emulator-5554": "device"})
		with self.assertRaisesRegex(android_run.RunError, "device 'R5CT' isn't connected \\(adb devices lists emulator-5554 device\\). Plug it in"):
			self.run_quietly(self.args(serial="R5CT"))

	def test_unauthorized_device_is_named(self):
		self.write_state(devices={"R5CT": "unauthorized"})
		with self.assertRaisesRegex(android_run.RunError, "hasn't authorized this computer. Accept the prompt on the device"):
			self.run_quietly(self.args(serial="R5CT"))

	def test_no_device_chosen_is_an_error(self):
		self.write_state(devices={"emulator-5554": "device"})
		with self.assertRaisesRegex(android_run.RunError, "no device chosen. Pass --serial"):
			self.run_quietly(self.args())
		self.assertFalse([call for call in self.calls() if "ShalltearTests" in call])

	def test_emulator_exit_before_boot_names_its_lines(self):
		(self.tools_dir / "crash").write_text("", encoding="utf-8")
		self.write_state(boot=[""])
		with self.assertRaisesRegex(android_run.RunError, "emulator-5554 exited \\(1\\) before it booted(.|\\n)*no accelerator"):
			self.run_quietly(self.args(emulator=True))

	def test_avd_lives_under_a_scratch_folder(self):
		self.run_quietly(self.args(emulator=True))
		started = json.loads((self.tools_dir / "emulator.json").read_text(encoding="utf-8"))
		home = Path(started["home"])
		self.assertNotEqual(home, Path.home() / ".android" / "avd")
		self.assertFalse(home.exists())
		self.assertIn("image.sysdir.1=system-images/android-33/aosp_atd/x86_64/\n", started["config"])
		self.assertEqual(started["sdk"], str(self.root / "sdk"))
		for flag in ("-no-window", "-no-audio", "-no-boot-anim", "-no-snapshot"):
			self.assertIn(flag, started["arguments"])

	def test_page_size_picks_the_image(self):
		self.run_quietly(self.args(emulator=True, page_size=16))
		started = json.loads((self.tools_dir / "emulator.json").read_text(encoding="utf-8"))
		self.assertIn("image.sysdir.1=system-images/android-36/google_apis_ps16k/x86_64/\n", started["config"])

	def test_host_architecture_picks_matching_abi_image(self):
		versions = {"test": {"systemImages": [
			{"path": "system-images;android-33;aosp_atd;x86_64", "api": 33, "tag": "aosp_atd", "abi": "x86_64", "pageSize": 4096},
			{"path": "system-images;android-33;aosp_atd;arm64-v8a", "api": 33, "tag": "aosp_atd", "abi": "arm64-v8a", "pageSize": 4096},
		]}}
		with mock.patch.object(android_run.platform, "machine", lambda: "arm64"):
			self.assertEqual(android_run.pick_image(versions, 4096)["abi"], "arm64-v8a")
		with mock.patch.object(android_run.platform, "machine", lambda: "x86_64"):
			self.assertEqual(android_run.pick_image(versions, 4096)["abi"], "x86_64")

	def test_binary_and_checkout_are_pushed(self):
		checkout = self.root / "checkout"
		for folder in ("EngineAssets", "External/Submodules/ufbx/data"):
			(checkout / folder).mkdir(parents=True)
		android_run.push_files(self.tools, "0123456789", self.tree, checkout=checkout, say=lambda text: None)
		pushes = [call.split() for call in self.calls() if " push --sync " in call]
		self.assertEqual(pushes[0][-2:], [str(self.tree / "bin"), android_run.DEVICE_ROOT])
		remotes = {Path(push[-2]).name: push[-1] for push in pushes}
		self.assertEqual(remotes["EngineAssets"], android_run.DEVICE_ROOT)
		self.assertEqual(remotes["data"], android_run.DEVICE_ROOT + "/External/Submodules/ufbx")
		self.assertNotIn("Samples", remotes)

	def test_missing_binary_is_named(self):
		(self.tree / "bin" / "ShalltearTests").unlink()
		with self.assertRaisesRegex(android_run.RunError, "ShalltearTests was not found. Run cmake --build"):
			self.run_quietly(self.args(serial="0123456789"))

	def test_device_command_quotes_the_filter(self):
		command = android_run.device_command(["--gtest_filter=A.*:B.*-C.D"])
		self.assertTrue(command.endswith(" ./ShalltearTests '--gtest_filter=A.*:B.*-C.D'"), command)
		self.assertIn(f"TMPDIR={android_run.DEVICE_ROOT}/tmp", command)
		self.assertTrue(command.startswith(f"cd {android_run.DEVICE_ROOT}/bin && "))

	def package_tree(self):
		(self.tree / "bin" / "libShalltearTests.so").write_bytes(b"\x7fELF library")
		(self.tree / "bin" / "Android").mkdir()
		(self.tree / "bin" / "Android" / "classes.dex").write_bytes(b"dex\n035\0")
		(self.tree / "bin" / "Android" / "Network.dex").write_bytes(b"dex\n035\0network")
		(self.tree / "CMakeCache.txt").write_text("CMAKE_BUILD_TYPE:STRING=Release\nSHALLTEAR_ANDROID_ABI:STRING=x86_64\n", encoding="utf-8")

	def run_package_quietly(self, **overrides):
		apk = self.root / "tests.apk"
		apk.write_bytes(b"PK")
		with mock.patch.object(android_run, "build_package", lambda tree, tools, work, say, network_dex=True: apk), \
				mock.patch.object(android_run, "PACKAGE_POLL_SECONDS", 0.01):
			return self.run_quietly(self.args(package=True, **overrides))

	def test_package_exit_code_is_the_tests(self):
		self.package_tree()
		self.write_state(devices={"0123456789": "device"}, logcat=[
			"I/ShalltearTests: [==========] 6 tests from 1 test suite ran.",
			"I/Shalltear: [Application] game exited with code 1",
		])
		self.assertEqual(self.run_package_quietly(serial="0123456789"), 1)
		calls = self.calls()
		self.assertTrue([call for call in calls if call.startswith("-s 0123456789 install ")])
		self.assertEqual(calls[-1], "-s 0123456789 uninstall dev.shalltear.tests")
		self.assertFalse([call for call in calls if " push --sync " in call])
		pushes = [call for call in calls if " push " in call]
		self.assertEqual(len(pushes), len(android_run.CHECKOUT_FILES))
		self.assertTrue(any(call.endswith(" /data/local/tmp/shalltear-checkout/Source/Tests/Fixtures/Network/localhost.p12") for call in pushes), pushes)
		self.assertTrue(any(call.endswith(" /data/local/tmp/shalltear-checkout/Source/Tests/Fixtures/Network/ca-first.p12") for call in pushes), pushes)
		sizes = json.loads((self.tools_dir / "state.json").read_text(encoding="utf-8"))["staged"]
		for rel in ("Source/Tests/Fixtures/Network/localhost.p12", "Source/Tests/Fixtures/Network/ca-first.p12"):
			fixture = android_run.CHECKOUT_ROOT / rel
			self.assertEqual(sizes[f"files/checkout/{rel}"], fixture.stat().st_size)
		self.assertIn("-s 0123456789 shell rm -rf /data/local/tmp/shalltear-checkout", calls)

	def test_package_copy_never_written_is_named(self):
		self.package_tree()
		self.write_state(devices={"0123456789": "device"}, staging_fails=True,
						 logcat=["I/Shalltear: [Application] game exited with code 0"])
		with self.assertRaisesRegex(android_run.RunError, r"couldn't copy LICENSE.txt \(\d+ B\) into dev.shalltear.tests(.|\n)*No such file"):
			self.run_package_quietly(serial="0123456789")
		self.assertFalse([call for call in self.calls() if " am start " in call])

	def test_package_starts_the_library_with_the_filter(self):
		self.package_tree()
		self.write_state(devices={"0123456789": "device"}, logcat=["I/Shalltear: [Application] game exited with code 0"])
		self.assertEqual(self.run_package_quietly(serial="0123456789", filter="AndroidContentTest.*"), 0)
		starts = [call for call in self.calls() if " am start " in call]
		self.assertEqual(len(starts), 1)
		self.assertIn("-n dev.shalltear.tests/dev.shalltear.player.PlayerActivity", starts[0])
		self.assertIn("--es lib ShalltearTests --es args '--gtest_filter=AndroidContentTest.*'", starts[0])

	def test_package_default_filter_is_the_package_suites(self):
		self.assertEqual(android_run.start_command([f"--gtest_filter={android_run.PACKAGE_FILTER}"]),
						 "am start -n dev.shalltear.tests/dev.shalltear.player.PlayerActivity --es lib ShalltearTests "
						 "--es args '--gtest_filter=AndroidContentTest.*:AndroidProcessTest.*:AndroidWindowTest.*:AndroidInputTest.*:"
						 "AndroidLifecycleTest.*:AndroidInsetsTest.*:AndroidSensorTest.*:AndroidPermissionTest.*:AndroidTLSTest.*:"
						 "AndroidDexTest.*:AndroidPacingTest.*:NetworkHTTPFixture.*:NetworkTLSFixture.*:NetworkTLSIdentityTest.*:AndroidFontFallbackTest.*'")

	def test_package_without_exit_line_is_a_crash(self):
		self.package_tree()
		self.write_state(devices={"0123456789": "device"}, logcat=[
			"I/ShalltearTests: [ RUN      ] AndroidContentTest.ReadsAtOffsets",
			"F/libc: Fatal signal 11 (SIGSEGV), code 1 (SEGV_MAPERR)",
		])
		with self.assertRaisesRegex(android_run.RunError, "without an exit code(.|\\n)*Fatal signal 11"):
			self.run_package_quietly(serial="0123456789")
		self.assertEqual(self.calls()[-1], "-s 0123456789 uninstall dev.shalltear.tests")

	def test_package_install_failure_is_named(self):
		self.package_tree()
		self.write_state(devices={"0123456789": "device"}, install="Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]")
		with self.assertRaisesRegex(android_run.RunError, "couldn't install tests.apk(.|\\n)*INSUFFICIENT_STORAGE"):
			self.run_package_quietly(serial="0123456789")

	def test_package_needs_the_library(self):
		with self.assertRaisesRegex(android_run.RunError, "libShalltearTests.so was not found. Run cmake --build"):
			self.run_quietly(self.args(serial="0123456789", package=True))

	def test_package_stores_the_library_and_one_fixture(self):
		self.package_tree()
		work = self.root / "work"
		work.mkdir()

		def stand_in_tool(command, what):
			parts = [str(part) for part in command]
			if what == "aapt2 link":
				with zipfile.ZipFile(parts[parts.index("-o") + 1], "w") as archive:
					archive.writestr("AndroidManifest.xml", b"binary manifest")
			elif what == "zipalign":
				shutil.copyfile(parts[-2], parts[-1])
			elif what == "apksigner sign":
				shutil.copyfile(parts[-1], parts[parts.index("--out") + 1])

		versions = {"buildTools": {"version": "37.0.0"}, "jdk": {"version": "21"}, "platform": {"api": 36}, "minAPI": 33, "targetAPI": 36}
		with mock.patch.object(android_run, "run_tool", stand_in_tool):
			apk = android_run.build_package(self.tree, android_run.PackageTools(self.root / "android", versions), work, say=lambda text: None)
		with zipfile.ZipFile(apk) as archive:
			entries = {info.filename: info for info in archive.infolist()}
			self.assertEqual(entries["lib/x86_64/libShalltearTests.so"].compress_type, zipfile.ZIP_STORED)
			self.assertEqual(entries["classes.dex"].compress_type, zipfile.ZIP_STORED)
			self.assertEqual(entries["classes2.dex"].compress_type, zipfile.ZIP_STORED)
			stored = entries["assets/AndroidContentTest/Stored.bin"]
			self.assertEqual(stored.compress_type, zipfile.ZIP_STORED)
			self.assertEqual(stored.file_size, android_run.FIXTURE_STORED_SIZE)
			self.assertEqual(archive.read(stored)[:4], bytes([0, 158, 60, 218]))
			self.assertEqual(entries["assets/AndroidContentTest/Compressed.bin"].compress_type, zipfile.ZIP_DEFLATED)
		manifest = (work / "AndroidManifest.xml").read_text(encoding="utf-8")
		self.assertIn('package="dev.shalltear.tests"', manifest)
		self.assertIn('android:extractNativeLibs="false"', manifest)

	def test_package_without_network_dex_has_one_dex(self):
		self.package_tree()
		work = self.root / "work"
		work.mkdir()

		def stand_in_tool(command, what):
			parts = [str(part) for part in command]
			if what == "aapt2 link":
				with zipfile.ZipFile(parts[parts.index("-o") + 1], "w") as archive:
					archive.writestr("AndroidManifest.xml", b"binary manifest")
			elif what == "zipalign":
				shutil.copyfile(parts[-2], parts[-1])
			elif what == "apksigner sign":
				shutil.copyfile(parts[-1], parts[parts.index("--out") + 1])

		versions = {"buildTools": {"version": "37.0.0"}, "jdk": {"version": "21"}, "platform": {"api": 36}, "minAPI": 33, "targetAPI": 36}
		with mock.patch.object(android_run, "run_tool", stand_in_tool):
			apk = android_run.build_package(self.tree, android_run.PackageTools(self.root / "android", versions), work, say=lambda text: None,
											network_dex=False)
		with zipfile.ZipFile(apk) as archive:
			names = archive.namelist()
		self.assertIn("classes.dex", names)
		self.assertNotIn("classes2.dex", names)

	def test_tag_lines_split_at_the_first_colon(self):
		self.assertEqual(android_run.parse_tag_line("I/ShalltearTests: [  PASSED  ] 6 tests."), ("ShalltearTests", "[  PASSED  ] 6 tests."))
		self.assertEqual(android_run.parse_tag_line("read: unexpected EOF"), ("", "read: unexpected EOF"))


if __name__ == "__main__":
	unittest.main()
