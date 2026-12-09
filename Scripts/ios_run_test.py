#!/usr/bin/env python3
"""Unit tests for Scripts/ios_run.py (no Simulator required).
"""

import json
import os
import plistlib
import tempfile
import time
import unittest
from pathlib import Path

import ios_run


class IOSRunTest(unittest.TestCase):

	def test_pick_simulator_prefers_booted_then_newest_iphone(self):
		devices = {
			"devices": {
				"com.apple.CoreSimulator.SimRuntime.iOS-17-5": [
					{"name": "iPhone 15", "udid": "OLD-BOOTED", "state": "Booted", "isAvailable": True},
				],
				"com.apple.CoreSimulator.SimRuntime.iOS-18-2": [
					{"name": "iPad Pro", "udid": "NEW-IPAD", "state": "Shutdown", "isAvailable": True},
					{"name": "iPhone 16 Pro", "udid": "NEW-IPHONE", "state": "Shutdown", "isAvailable": True},
				],
				"com.apple.CoreSimulator.SimRuntime.tvOS-18-2": [
					{"name": "Apple TV", "udid": "TV-1", "state": "Booted", "isAvailable": True},
				],
			}
		}
		self.assertEqual(ios_run.pick_simulator(devices)["udid"], "OLD-BOOTED")

		devices["devices"]["com.apple.CoreSimulator.SimRuntime.iOS-17-5"][0]["state"] = "Shutdown"
		self.assertEqual(ios_run.pick_simulator(devices)["udid"], "NEW-IPHONE")

		self.assertEqual(ios_run.pick_simulator(devices, requested="NEW-IPAD")["udid"], "NEW-IPAD")
		self.assertEqual(ios_run.pick_simulator(devices, requested="iPad Pro")["udid"], "NEW-IPAD")

		with self.assertRaises(ios_run.RunError):
			ios_run.pick_simulator(devices, requested="Nonexistent")

	def test_build_info_plist_parses_cleanly(self):
		text = ios_run.build_info_plist(bundle_id="com.example.tests", executable_name="TestBin", min_os="17.0")
		parsed = plistlib.loads(text.encode("utf-8"))
		self.assertEqual(parsed["CFBundleIdentifier"], "com.example.tests")
		self.assertEqual(parsed["CFBundleExecutable"], "TestBin")
		self.assertEqual(parsed["MinimumOSVersion"], "17.0")
		self.assertTrue(parsed["LSRequiresIPhoneOS"])
		self.assertTrue(parsed["NSAppTransportSecurity"]["NSAllowsLocalNetworking"])

	def test_assemble_app_bundle_stages_files_and_plist(self):
		with tempfile.TemporaryDirectory() as tmp:
			root = Path(tmp)
			checkout = root / "checkout"
			(checkout / "EngineAssets" / "Shaders").mkdir(parents=True)
			(checkout / "Source" / "Tests" / "Fixtures").mkdir(parents=True)
			(checkout / "LICENSE.txt").write_text("MIT", encoding="utf-8")
			(checkout / "CMakePresets.json").write_text("{}", encoding="utf-8")
			(checkout / "EngineAssets" / "Shaders" / "Test.hlsl").write_text("// shader", encoding="utf-8")
			(checkout / "Source" / "Tests" / "Fixtures" / "sample.txt").write_text("hi", encoding="utf-8")

			binary = root / "ShalltearTests"
			binary.write_bytes(b"\xcf\xfa\xed\xfe")
			shaders = root / "cooked.slprebuilt"
			shaders.write_bytes(b"SLPS")

			app = root / "ShalltearTests.app"
			ios_run.assemble_app_bundle(binary, app, shader_file=shaders, checkout=checkout)

			self.assertTrue((app / "ShalltearTests").is_file())
			self.assertTrue(os.access(app / "ShalltearTests", os.X_OK))
			self.assertTrue((app / "Info.plist").is_file())
			self.assertEqual((app / ios_run.SHADER_FILE).read_bytes(), b"SLPS")
			self.assertTrue((app / "LICENSE.txt").is_file())
			self.assertTrue((app / "EngineAssets" / "Shaders" / "Test.hlsl").is_file())
			self.assertTrue((app / "Source" / "Tests" / "Fixtures" / "sample.txt").is_file())

	def test_parse_exit_code_reads_sentinel_and_fallback(self):
		self.assertEqual(ios_run.parse_exit_code("foo\nSHALLTEAR_IOS_EXIT=0\nbar"), 0)
		self.assertEqual(ios_run.parse_exit_code("foo\nSHALLTEAR_IOS_EXIT=2\n"), 2)
		self.assertEqual(ios_run.parse_exit_code("[  PASSED  ] 4 tests."), 0)
		self.assertEqual(ios_run.parse_exit_code("[  FAILED  ] 1 test."), 1)
		self.assertIsNone(ios_run.parse_exit_code("incomplete output"))
		# non-zero process exit (e.g. teardown abort/crash) must never be masked as pass
		self.assertEqual(ios_run.parse_exit_code("[  PASSED  ] 4 tests.\n", process_returncode=-6), -6)
		self.assertEqual(ios_run.parse_exit_code("SHALLTEAR_IOS_EXIT=0\n", process_returncode=-11), -11)

	def test_shader_inputs_digest_changes_on_modification(self):
		with tempfile.TemporaryDirectory() as tmp:
			checkout = Path(tmp)
			shader = checkout / "EngineAssets" / "Shaders" / "A.hlsl"
			shader.parent.mkdir(parents=True)
			shader.write_text("float4 main() { return 0; }", encoding="utf-8")
			d1 = ios_run.shader_inputs_digest(checkout)
			shader.write_text("float4 main() { return 1; } // changed", encoding="utf-8")
			d2 = ios_run.shader_inputs_digest(checkout)
			self.assertNotEqual(d1, d2)

	def test_parse_gtest_failures_captures_failed_and_in_progress(self):
		log = "\n".join([
			"[ RUN      ] Suite.Ok",
			"[       OK ] Suite.Ok (1 ms)",
			"[ RUN      ] Suite.Bad",
			"Source/Tests/Private/Foo.cpp:42: Failure",
			"Expected: 1 == 2",
			"[  FAILED  ] Suite.Bad (2 ms)",
			"[ RUN      ] Suite.Crashed",
			"about to fault",
		])
		failed, in_progress = ios_run.parse_gtest_failures(log)
		self.assertEqual(len(failed), 1)
		self.assertEqual(failed[0][0], "Suite.Bad")
		self.assertIn("Source/Tests/Private/Foo.cpp:42: Failure", failed[0][1])
		self.assertEqual(in_progress, "Suite.Crashed")

	def test_summarize_crash_report_and_emit_github_annotations(self):
		with tempfile.TemporaryDirectory() as tmp:
			reports = Path(tmp)
			header = json.dumps({"app_name": "ShalltearTests"})
			body = json.dumps({
				"exception": {"type": "EXC_BAD_ACCESS", "signal": "SIGSEGV", "subtype": "KERN_INVALID_ADDRESS"},
				"termination": {"namespace": "SIGNAL", "code": 11, "indicator": "Segmentation fault: 11", "reasons": []},
				"asi": {"CoreFoundation": ["fatal assertion"]},
				"faultingThread": 0,
				"usedImages": [{"name": "ShalltearTests"}, {"name": "Metal"}],
				"threads": [{"frames": [
					{"imageIndex": 1, "symbol": "-[MTLSimDevice newBuffer]"},
					{"imageIndex": 0, "symbol": "Shalltear::RHI::Device::Create"},
				]}],
			})
			(reports / "ShalltearTests-2026-12-09.ips").write_text(header + "\n" + body, encoding="utf-8")

			summary = ios_run.summarize_crash_report("ShalltearTests", time.time() - 5, reports_dir=reports)
			self.assertIn("EXC_BAD_ACCESS", summary)
			self.assertIn("Segmentation fault: 11", summary)
			self.assertIn("Metal:-[MTLSimDevice newBuffer]", summary)

			emitted = []
			ios_run.emit_github_annotations(
				"[ RUN      ] RHIFixture.Smoke\nlast line before crash\n",
				0,
				binary_name="ShalltearTests",
				started_epoch=time.time() - 5,
				extra_error="test run ended without reporting exit status",
				environment={"GITHUB_ACTIONS": "true"},
				say=emitted.append,
				reports_dir=reports,
			)
			joined = "\n".join(emitted)
			self.assertIn("::error title=iOS Simulator::", joined)
			self.assertIn("in_progress=RHIFixture.Smoke", joined)
			self.assertIn("EXC_BAD_ACCESS", joined)

			emitted_fail = []
			ios_run.emit_github_annotations(
				"[ RUN      ] Suite.Bad\n/ws/Source/Tests/Private/Foo.cpp:42: Failure\nExpected 1\n[  FAILED  ] Suite.Bad (1 ms)\n",
				1,
				environment={"GITHUB_ACTIONS": "true", "GITHUB_WORKSPACE": "/ws"},
				say=emitted_fail.append,
			)
			self.assertEqual(len(emitted_fail), 1)
			self.assertIn("file=Source/Tests/Private/Foo.cpp,line=42,title=Suite.Bad", emitted_fail[0])


if __name__ == "__main__":
	unittest.main()
