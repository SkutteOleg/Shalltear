import argparse
import json
import shutil
import subprocess
import tempfile
import unittest
import urllib.request
from pathlib import Path

import web_browser_suite
import web_run

SUITE_OUTPUT = "build-web-static-release: 7702 of 7702 tests in chrome.exe, 1 page\nbuild-web-static-release: ran 7702, passed 6478, skipped 1224, failed 0 in 151 s\n"


class Finished:

	def __init__(self, code, stdout, stderr=""):
		self.returncode = code
		self.stdout = stdout
		self.stderr = stderr


class StandInBrowser:

	def __init__(self, root, welcome=True, no_adapter=()):
		self.root = Path(root)
		self.welcome = welcome
		self.no_adapter = no_adapter
		self.commands = []

	def __call__(self, name, command, log_path, timeout, **kwargs):
		self.commands.append((name, command))
		output = ""
		code = 0
		if name.startswith("Release suite"):
			output = SUITE_OUTPUT
		elif " build (" in name:
			project = Path(command[command.index("--project") + 1])
			(project / "Builds" / "Web").mkdir(parents=True)
			(project / "Builds" / "Web" / "index.html").write_text("<html><body></body></html>", encoding="utf-8")
		elif name.startswith("session"):
			output = "[TouchPlayground] welcome back, Ada\n" if self.welcome else "index.html: exit code 0, then exit code 0\n"
		elif any(name.endswith(f"({browser})") for browser in self.no_adapter):
			output = f"[web_run] {web_browser_suite.NO_ADAPTER} Use Chrome or Edge 137 (or newer).\nindex.html: no exit code in 3 s\n"
			code = 1
		Path(log_path).write_text(output, encoding="utf-8")
		return {"name": name, "exit": code, "seconds": 1.0, "log": str(log_path), "output": output}


class BrowserSuiteTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.tree = self.root / "build-web-static-release"
		(self.tree / "bin").mkdir(parents=True)
		(self.tree / "bin" / "ShalltearTests.js").write_text("", encoding="utf-8")
		self.editor = self.root / "Shalltear.exe"
		self.editor.write_text("", encoding="utf-8")

	def arguments(self, browsers="cft,firefox"):
		return argparse.Namespace(browser=browsers, tree=str(self.tree), editor=str(self.editor), frames=900, out=str(self.root / "out"),
								  timeout=60)

	def test_runner_summary_becomes_counts(self):
		self.assertEqual(web_browser_suite.suite_counts(SUITE_OUTPUT), {"ran": 7702, "passed": 6478, "skipped": 1224, "failed": 0})
		self.assertEqual(web_browser_suite.suite_counts("no summary"), {})

	def test_step_past_its_time_is_stopped_and_failed(self):
		def expire(*args, **kwargs):
			raise subprocess.TimeoutExpired("tool", 60)

		step = web_browser_suite.run_step("suite", ["tool"], self.root / "suite.log", 60, run=expire)
		self.assertEqual(step["exit"], -1)
		self.assertIn("suite ran past 60 s and was stopped", step["output"])

	def test_each_browser_runs_the_suite_the_sample_and_the_session(self):
		browser = StandInBrowser(self.root)
		self.assertEqual(web_browser_suite.run_suite(self.arguments(), step=browser), 0)
		names = [name for name, _ in browser.commands]
		self.assertEqual(names, ["Release suite (cft)", "Release suite (firefox)", "TouchPlayground build (Web)", "TouchPlayground (cft)", "session (cft)",
								 "TouchPlayground (firefox)", "session (firefox)", "CoinCollector build (Web)", "CoinCollector (cft)",
								 "CoinCollector (firefox)", "TerrainIsland build (Web)", "TerrainIsland (cft)", "TerrainIsland (firefox)"])
		session = dict(browser.commands)["session (cft)"]
		self.assertIn("--reload", session)
		self.assertIn(str(web_browser_suite.SESSION), session)
		report = (self.root / "out" / "report.md").read_text(encoding="utf-8")
		self.assertIn("| Release suite (cft) | passed | 6478 passed, 0 failed, 1224 skipped of 7702 |", report)
		self.assertIn("| session (firefox) | passed | the reload read the saved name |", report)

	def test_session_without_the_saved_name_fails(self):
		browser = StandInBrowser(self.root, welcome=False)
		self.assertEqual(web_browser_suite.run_suite(self.arguments("cft"), step=browser), 1)
		report = (self.root / "out" / "report.md").read_text(encoding="utf-8")
		self.assertIn("| session (cft) | FAILED (exit 1) | the reload didn't read the saved name |", report)

	def test_page_without_an_adapter_is_skipped(self):
		browser = StandInBrowser(self.root, no_adapter=("firefox",))
		self.assertEqual(web_browser_suite.run_suite(self.arguments(), step=browser), 0)
		self.assertNotIn("session (firefox)", [name for name, _ in browser.commands])
		report = (self.root / "out" / "report.md").read_text(encoding="utf-8")
		self.assertIn("| TouchPlayground (firefox) | skipped | the browser has no WebGPU adapter |", report)
		self.assertIn("| CoinCollector (firefox) | skipped | the browser has no WebGPU adapter |", report)
		self.assertIn("| TerrainIsland (firefox) | skipped | the browser has no WebGPU adapter |", report)
		self.assertIn("| session (cft) | passed | the reload read the saved name |", report)

	def test_missing_tree_is_reported(self):
		shutil.rmtree(self.tree)
		self.assertEqual(web_browser_suite.run_suite(self.arguments(), step=StandInBrowser(self.root)), 1)

	def test_session_file_and_web_profile_exist(self):
		steps = json.loads(web_browser_suite.SESSION.read_text(encoding="utf-8"))
		self.assertTrue(any("type" in step for step in steps))
		self.assertTrue(any(step.get("key") == "Enter" for step in steps))
		for name in web_browser_suite.SAMPLES:
			profile = json.loads((web_browser_suite.SAMPLES_DIR / name / "BuildProfiles" / "Web.buildprofile").read_text(encoding="utf-8"))
			self.assertEqual(profile["target"], "Web")

	def test_runner_serves_the_session_script_in_the_page(self):
		(self.root / "index.html").write_text("<html><body><canvas id=\"canvas\"></canvas></body></html>", encoding="utf-8")
		session = self.root / "session.json"
		session.write_text('[{"after": 10, "key": "Enter"}]', encoding="utf-8")
		server = web_run.serve(self.root, web_run.Sink(), 0, None, session)
		self.addCleanup(server.server_close)
		self.addCleanup(server.shutdown)
		base = f"http://127.0.0.1:{server.server_address[1]}"
		page = urllib.request.urlopen(f"{base}/index.html").read().decode("utf-8")
		self.assertIn('<script src="/test/session.js"></script></body>', page)
		self.assertEqual(urllib.request.urlopen(f"{base}/test/session.json").read(), session.read_bytes())
		self.assertIn(b"reload", urllib.request.urlopen(f"{base}/test/session.js").read())


if __name__ == "__main__":
	unittest.main()
