import argparse
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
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
for _ in range(600):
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

	def write_state(self, devices=None, boot=None, exit_code=0):
		state = {"devices": devices or {}, "boot": boot or ["1"], "exit": exit_code}
		(self.tools_dir / "state.json").write_text(json.dumps(state), encoding="utf-8")

	def calls(self):
		path = self.tools_dir / "calls.log"
		return path.read_text(encoding="utf-8").splitlines() if path.exists() else []

	def args(self, **overrides):
		values = {"tree": str(self.tree), "serial": None, "emulator": False, "page_size": 4, "memory": 2048, "gpu": "swiftshader_indirect",
				  "filter": None, "log": None,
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

	def test_binary_and_checkout_are_pushed(self):
		self.write_state(devices={"0123456789": "device"})
		self.run_quietly(self.args(serial="0123456789"))
		pushes = [call.split() for call in self.calls() if " push --sync " in call]
		self.assertEqual(pushes[0][-2:], [str(self.tree / "bin"), android_run.DEVICE_ROOT])
		remotes = {Path(push[-2]).name: push[-1] for push in pushes}
		self.assertEqual(remotes["EngineAssets"], android_run.DEVICE_ROOT)
		self.assertEqual(remotes["data"], android_run.DEVICE_ROOT + "/External/Submodules/ufbx")

	def test_missing_binary_is_named(self):
		(self.tree / "bin" / "ShalltearTests").unlink()
		with self.assertRaisesRegex(android_run.RunError, "ShalltearTests was not found. Run cmake --build"):
			self.run_quietly(self.args(serial="0123456789"))

	def test_device_command_quotes_the_filter(self):
		command = android_run.device_command(["--gtest_filter=A.*:B.*-C.D"])
		self.assertTrue(command.endswith(" ./ShalltearTests '--gtest_filter=A.*:B.*-C.D'"), command)
		self.assertIn(f"TMPDIR={android_run.DEVICE_ROOT}/tmp", command)
		self.assertTrue(command.startswith(f"cd {android_run.DEVICE_ROOT}/bin && "))


if __name__ == "__main__":
	unittest.main()
