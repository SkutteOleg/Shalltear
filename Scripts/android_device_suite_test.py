import argparse
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import android_device_suite
import android_run
import android_run_test

PROPERTIES = {"ro.product.model": "sdk_gphone64_x86_64", "ro.build.version.release": "13", "ro.build.version.sdk": "33", "ro.product.cpu.abi": "x86_64"}

SUITE_OUTPUT = """[==========] Running 12 tests from 3 test suites.
[==========] 12 tests from 3 test suites ran. (812 ms total)
[  PASSED  ] 9 tests.
[  SKIPPED ] 2 tests, listed below:
[  SKIPPED ] DeviceReportTest.ListsEachRequiredFeature
[  SKIPPED ] DeviceReportTest.FormatSupportFollowsTheDevice
[  FAILED  ] 1 test, listed below:
[  FAILED  ] AndroidPacingTest.RequestsTheTargetRate
"""


class Finished:

	def __init__(self, code, stdout, stderr=""):
		self.returncode = code
		self.stdout = stdout
		self.stderr = stderr


class DeviceSuiteTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)

	def test_gtest_summary_becomes_counts(self):
		self.assertEqual(android_device_suite.gtest_counts(SUITE_OUTPUT), {"ran": 12, "passed": 9, "failed": 1, "skipped": 2})
		self.assertEqual(android_device_suite.gtest_counts("no tests ran"), {"ran": 0, "passed": 0, "failed": 0, "skipped": 0})

	def test_step_keeps_its_output_code_and_time(self):
		ticks = iter([10.0, 14.5])
		step = android_device_suite.run_step("suite", ["tool"], self.root / "suite.log", 60,
											 run=lambda *args, **kwargs: Finished(3, "out\n", "err\n"), clock=lambda: next(ticks))
		self.assertEqual((step["exit"], step["seconds"], step["output"]), (3, 4.5, "out\nerr\n"))
		self.assertEqual((self.root / "suite.log").read_text(encoding="utf-8"), "out\nerr\n")

	def test_step_past_its_time_is_stopped_and_failed(self):
		def expire(*args, **kwargs):
			raise subprocess.TimeoutExpired("tool", 60)

		step = android_device_suite.run_step("soak", ["tool"], self.root / "soak.log", 60, run=expire)
		self.assertEqual(step["exit"], -1)
		self.assertIn("soak ran past 60 s and was stopped", step["output"])

	def test_profile_and_tree_follow_the_abi(self):
		self.assertEqual(android_device_suite.PROFILES["arm64-v8a"], "Phone")
		self.assertEqual(android_device_suite.PROFILES["x86_64"], "Emulator")
		self.assertEqual(android_device_suite.TREES["x86_64"], "build-android-x64-static-release")
		for profile in android_device_suite.PROFILES.values():
			self.assertTrue((android_device_suite.SAMPLE_DIR / "BuildProfiles" / f"{profile}.buildprofile").is_file(), profile)

	def test_report_lists_each_step(self):
		steps = [{"name": "Release suite", "exit": 0, "seconds": 812.4, "log": "suite.log", "counts": {"ran": 12, "passed": 10, "failed": 0, "skipped": 2}},
				 {"name": "sample (Emulator)", "exit": 1, "seconds": 41.0, "log": "sample.log", "detail": "the game didn't run"}]
		device = {"serial": "emulator-5554", "model": "sdk_gphone64_x86_64", "release": "13", "api": "33", "abi": "x86_64"}
		text = android_device_suite.write_report(self.root / "report.md", device, steps, "0123456789ab")
		self.assertIn("# Android device suite: sdk_gphone64_x86_64 (emulator-5554)", text)
		self.assertIn("Android 13 (API 33), x86_64, engine 0123456789ab", text)
		self.assertIn("| Release suite | passed | 10 passed, 0 failed, 2 skipped of 12 | 812 |", text)
		self.assertIn("| sample (Emulator) | FAILED (exit 1) | the game didn't run | 41 |", text)
		self.assertEqual((self.root / "report.md").read_text(encoding="utf-8"), text)

	def test_sample_is_compiled_then_built_and_run(self):
		command = android_device_suite.sample_command("Shalltear.exe", self.root / "TouchPlayground", "Emulator", "emulator-5554", 600)
		self.assertEqual(command, ["Shalltear.exe", "--project", str(self.root / "TouchPlayground"), "--index", "--compile", "--build", "Emulator",
								   "--run", "emulator-5554", "--frames", "600"])

	def run_suite(self, soak_cycles):
		tree = self.root / "build-android-x64-static-release"
		(tree / "bin").mkdir(parents=True)
		(tree / "bin" / "ShalltearTests").write_bytes(b"\x7fELF")
		(self.root / "Shalltear.exe").write_bytes(b"MZ")
		previous = os.getcwd()
		os.chdir(self.root)
		self.addCleanup(os.chdir, previous)
		args = argparse.Namespace(tree=str(tree), editor="Shalltear.exe", frames=120, soak_cycles=soak_cycles, out=str(self.root / "out"), timeout=60)
		commands = {}

		def step(name, command, log, timeout):
			commands[name] = command
			output = "the game on 'emulator-5556' exited with code 0\n" if name.startswith("sample") else "[  PASSED  ] 3 tests.\n"
			return {"name": name, "exit": 0, "seconds": 1.0, "log": str(log), "output": output}

		with contextlib.redirect_stdout(io.StringIO()):
			code = android_device_suite.run_suite(args, "emulator-5556", step=step, prop=lambda serial, name: PROPERTIES[name],
												  call=lambda *args, **kwargs: None)
		return code, commands

	def test_each_step_runs_on_the_chosen_device(self):
		code, commands = self.run_suite(2)
		self.assertEqual(code, 0)
		self.assertEqual(list(commands), ["Release suite", "test package", "sample (Emulator)", "soak"])
		for name in ("Release suite", "test package"):
			self.assertEqual(commands[name][3:5], ["--serial", "emulator-5556"], name)
		self.assertEqual(commands["sample (Emulator)"][-4:], ["--run", "emulator-5556", "--frames", "120"])
		self.assertEqual(commands["sample (Emulator)"][0], str((self.root / "Shalltear.exe").resolve()))
		self.assertEqual(commands["soak"][2:4], ["emulator-5556", "2"])

	def test_soak_of_no_cycles_is_left_out(self):
		code, commands = self.run_suite(0)
		self.assertEqual(code, 0)
		self.assertNotIn("soak", commands)
		self.assertNotIn("| soak |", (self.root / "out" / "report.md").read_text(encoding="utf-8"))

	def test_missing_editor_is_reported(self):
		tree = self.root / "build-android-x64-static-release"
		(tree / "bin").mkdir(parents=True)
		(tree / "bin" / "ShalltearTests").write_bytes(b"\x7fELF")
		args = argparse.Namespace(tree=str(tree), editor=str(self.root / "Missing.exe"), frames=120, soak_cycles=0, out=str(self.root / "out"),
								  timeout=60)
		output = io.StringIO()
		with contextlib.redirect_stdout(output):
			code = android_device_suite.run_suite(args, "emulator-5556", step=lambda *args: self.fail("a step ran"),
												  prop=lambda serial, name: PROPERTIES[name], call=lambda *args, **kwargs: None)
		self.assertEqual(code, 1)
		self.assertIn("Missing.exe was not found", output.getvalue())

	def test_serial_or_emulator_is_required(self):
		for arguments in ([], ["emulator-5554", "--emulator"]):
			output = io.StringIO()
			with mock.patch.object(sys, "argv", ["android_device_suite.py"] + arguments), contextlib.redirect_stdout(output):
				self.assertEqual(android_device_suite.main(), 1)
			self.assertIn("Error: no device chosen", output.getvalue())

	def test_emulator_boots_once_and_stops(self):
		tools_dir = self.root / "tools"
		tools_dir.mkdir()
		(tools_dir / "adb.py").write_text(android_run_test.STAND_IN_ADB, encoding="utf-8")
		(tools_dir / "emulator.py").write_text(android_run_test.STAND_IN_EMULATOR, encoding="utf-8")
		(tools_dir / "state.json").write_text(json.dumps({"devices": {"emulator-5554": "device"}, "boot": ["0", "1"], "exit": 0}), encoding="utf-8")
		versions = self.root / "AndroidVersions.json"
		versions.write_text(json.dumps({"test": {"systemImages": [
			{"path": "system-images;android-33;aosp_atd;x86_64", "api": 33, "tag": "aosp_atd", "abi": "x86_64", "pageSize": 4096}]}}), encoding="utf-8")
		tools = android_run.Tools([sys.executable, str(tools_dir / "adb.py")], [sys.executable, str(tools_dir / "emulator.py")], self.root / "sdk")
		with mock.patch.object(android_run, "port_free", lambda port: True), mock.patch.object(android_run, "BOOT_POLL_SECONDS", 0.01), \
				contextlib.redirect_stdout(io.StringIO()):
			with android_device_suite.running_emulator(60, tools, versions) as serial:
				self.assertEqual(serial, "emulator-5556")
				self.assertFalse((tools_dir / "killed-emulator-5556").exists())
		self.assertTrue((tools_dir / "killed-emulator-5556").exists())
		self.assertFalse((tools_dir / "killed-emulator-5554").exists())
		starts = [line for line in (tools_dir / "calls.log").read_text(encoding="utf-8").splitlines() if line == "start-server"]
		self.assertEqual(len(starts), 1)

	def test_sample_copy_has_the_project_and_no_build_output(self):
		project = android_device_suite.copy_sample(self.root / "TouchPlayground")
		for part in ("Assets/Scenes/Menu.scene", "Source/FingerPaint.cpp", "BuildProfiles/Phone.buildprofile", "Project.ini",
					 "Android/src/dev/shalltear/touchplayground/Battery.java"):
			self.assertTrue((project / part).is_file(), part)
		self.assertFalse((project / "Library").exists())


if __name__ == "__main__":
	unittest.main()
