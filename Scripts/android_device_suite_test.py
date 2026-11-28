import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import android_device_suite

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

	def test_sample_copy_has_the_project_and_no_build_output(self):
		project = android_device_suite.copy_sample(self.root / "TouchPlayground")
		for part in ("Assets/Scenes/Menu.scene", "Source/FingerPaint.cpp", "BuildProfiles/Phone.buildprofile", "Project.ini",
					 "Android/src/dev/shalltear/touchplayground/Battery.java"):
			self.assertTrue((project / part).is_file(), part)
		self.assertFalse((project / "Library").exists())


if __name__ == "__main__":
	unittest.main()
