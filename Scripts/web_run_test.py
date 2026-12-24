import contextlib
import gzip
import io
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from unittest import mock

import run_suite
import web_run

STAND_IN = r'''
import fnmatch
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

url = sys.argv[-1]
profile = next(a.split("=", 1)[1] for a in sys.argv if a.startswith("--user-data-dir="))
parsed = urllib.parse.urlsplit(url)
origin = f"{parsed.scheme}://{parsed.netloc}"
spec = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "spec.json")))
with open(spec["calls"], "a") as calls:
	calls.write(json.dumps({"url": url, "profile": profile, "pid": os.getpid()}) + "\n")
page = urllib.request.urlopen(url)
headers = {name: page.headers.get(name) for name in ("Cross-Origin-Opener-Policy", "Cross-Origin-Embedder-Policy")}
with open(os.path.join(profile, "visits.txt"), "a") as visits:
	visits.write("visit\n")
arguments = [a for a in urllib.parse.parse_qs(parsed.query).get("args", [""])[0].split(" ") if a]


def post(path, body):
	urllib.request.urlopen(urllib.request.Request(origin + path, data=body.encode("utf-8"), method="POST")).read()


lines = []


def say(text=""):
	lines.append(text)
	if len(lines) >= 4:
		flush()


def flush():
	if lines:
		post("/log", "\n".join(lines))
		lines.clear()


say("headers " + json.dumps(headers, sort_keys=True))
say("cache " + str(page.headers.get("Cache-Control")))
say("visits " + str(len(open(os.path.join(profile, "visits.txt")).read().split())))
if spec.get("page") == "exits":
	sys.stderr.write("starting\nFATAL: No usable sandbox!\n")
	sys.stderr.flush()
	sys.exit(7)
if spec.get("page") == "file":
	urllib.request.urlopen(urllib.request.Request(origin + "/file/shot.png", data=bytes(range(256)), method="POST")).read()
	try:
		urllib.request.urlopen(urllib.request.Request(origin + "/file/..%2Fescape.txt", data=b"x", method="POST")).read()
	except urllib.error.HTTPError as error:
		say("refused " + str(error.code))
	flush()
	post("/exit", "0")
	time.sleep(60)
if spec.get("page"):
	flush()
	if spec["page"] == "hang":
		time.sleep(60)
	if spec["page"] == "crash":
		post("/abort", "RuntimeError: unreachable")
		time.sleep(60)
	post("/exit", str(spec["page"]))
	time.sleep(60)
if "--gtest_list_tests" in arguments:
	for suite, cases in spec["suites"]:
		say(suite + ".")
		for name, _ in cases:
			say("  " + name)
	flush()
	post("/exit", "0")
	time.sleep(60)
pattern = next((a.split("=", 1)[1] for a in arguments if a.startswith("--gtest_filter=")), "")
positive, _, negative = pattern.partition("-")
wanted = [p for p in positive.split(":") if p] or ["*"]
unwanted = [p for p in negative.split(":") if p]
failed, ran = [], 0
for suite, cases in spec["suites"]:
	picked = [(name, how) for name, how in cases if any(fnmatch.fnmatchcase(suite + "." + name, p) for p in wanted)
			  and not any(fnmatch.fnmatchcase(suite + "." + name, p) for p in unwanted)]
	if not picked:
		continue
	say(f"[----------] {len(picked)} tests from {suite}")
	for name, how in picked:
		full = suite + "." + name
		ran += 1
		say(f"[ RUN      ] {full}")
		if how == "crash":
			flush()
			post("/abort", "RuntimeError: unreachable")
			time.sleep(60)
		if how == "hang":
			flush()
			time.sleep(60)
		if how == "fail":
			say("fake.cpp:7: Failure")
			say(f"[  FAILED  ] {full} (2 ms)")
			failed.append(full)
		else:
			say(f"[       OK ] {full} (1 ms)")
	say(f"[----------] {len(picked)} tests from {suite} (3 ms total)")
say(f"[==========] {ran} tests from 2 test suites ran. (5 ms total)")
flush()
post("/exit", "1" if failed else "0")
time.sleep(60)
'''

PAGE = "<!doctype html><title>stand-in</title>"


class StandIn:

	def __init__(self, suites=(), page=None, script=web_run.SUITE_SCRIPT):
		self.root = Path(tempfile.mkdtemp())
		self.tree = self.root / "build-web-static"
		self.folder = self.tree / "bin"
		self.folder.mkdir(parents=True)
		(self.folder / web_run.SUITE_PAGE).write_text(PAGE, encoding="utf-8")
		(self.folder / "game.html").write_text(PAGE, encoding="utf-8")
		if script:
			(self.folder / script).write_text("", encoding="utf-8")
		self.calls = self.root / "calls.txt"
		self.calls.write_text("", encoding="utf-8")
		(self.root / "spec.json").write_text(json.dumps({"suites": suites, "page": page, "calls": str(self.calls)}),
											 encoding="utf-8")
		script_path = self.root / "stand_in.py"
		script_path.write_text(STAND_IN, encoding="utf-8")
		self.browser = [sys.executable, str(script_path)]
		self.log = self.root / "web.log"
		self.log.write_bytes(b"")

	def runner(self, page=web_run.SUITE_PAGE):
		return web_run.PageRunner(self.folder, page, self.browser, "other", self.tree / "Testing" / "web-profiles", poll=0.05)

	def visits(self):
		return [json.loads(line) for line in self.calls.read_text(encoding="utf-8").splitlines() if line.strip()]

	@contextlib.contextmanager
	def as_browser(self):
		found, prepare = web_run.find_browser, web_run.prepare_suite
		web_run.find_browser = lambda name: (self.browser, "other")
		web_run.prepare_suite = lambda folder: None
		try:
			yield
		finally:
			web_run.find_browser, web_run.prepare_suite = found, prepare


def alive(pid):
	if web_run.toolchain.HOST_IS_WINDOWS:
		out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True)
		return str(pid) in out.stdout
	try:
		os.kill(pid, 0)
		return True
	except OSError:
		return False


def verdicts(results):
	return {name: result.verdict for name, result in results.items()}


def setUpModule():
	environment = mock.patch.dict(os.environ)
	environment.start()
	unittest.addModuleCleanup(environment.stop)
	for name in [name for name in os.environ if name.startswith("GITHUB_")]:
		del os.environ[name]


class PageTest(unittest.TestCase):

	def test_the_posted_exit_code_passes_through(self):
		stand_in = StandIn(page=3, script=None)
		code, _, killed = web_run.run_page(stand_in.runner("game.html"), [], 30, stand_in.log, echo=False)
		self.assertEqual((code, killed), (3, None))

	def test_the_page_gets_the_isolation_headers_and_its_arguments(self):
		stand_in = StandIn(page=0, script=None)
		runner = stand_in.runner("game.html")
		web_run.run_page(runner, ["--frames", "120"], 30, stand_in.log, echo=False)
		self.assertIn('headers {"Cross-Origin-Embedder-Policy": "require-corp", "Cross-Origin-Opener-Policy": "same-origin"}',
					  runner.lines)
		self.assertIn("args=--frames%20120", stand_in.visits()[0]["url"])
		self.assertIn("log=1", stand_in.visits()[0]["url"])

	def test_a_timeout_ends_the_browser(self):
		stand_in = StandIn(page="hang", script=None)
		started = time.monotonic()
		code, _, killed = web_run.run_page(stand_in.runner("game.html"), [], 2, stand_in.log, echo=False)
		self.assertIsNone(code)
		self.assertIsNotNone(killed)
		self.assertLess(time.monotonic() - started, 40)
		self.assertFalse(alive(stand_in.visits()[0]["pid"]))

	def test_a_stopped_page_is_no_exit_code(self):
		stand_in = StandIn(page="crash", script=None)
		runner = stand_in.runner("game.html")
		code, _, killed = web_run.run_page(runner, [], 30, stand_in.log, echo=False)
		self.assertEqual((code, killed), (None, None))
		self.assertEqual(runner.aborted, "RuntimeError: unreachable")
		self.assertFalse(alive(stand_in.visits()[0]["pid"]))

	def test_an_exited_browser_leaves_its_output(self):
		stand_in = StandIn(page="exits", script=None)
		runner = stand_in.runner("game.html")
		code, _, killed = web_run.run_page(runner, [], 30, stand_in.log, echo=False)
		self.assertEqual((code, killed), (None, None))
		self.assertEqual(runner.aborted, "browser exited (exit 7)")
		self.assertEqual(runner.browser_lines, ["starting", "FATAL: No usable sandbox!"])
		logged = stand_in.log.read_bytes()
		self.assertIn(b"[web_run] page stopped: browser exited (exit 7), its output:\n", logged)
		self.assertIn(b"[web_run] FATAL: No usable sandbox!\n", logged)

	def test_a_posted_file_lands_in_the_files_folder(self):
		stand_in = StandIn(page="file", script=None)
		files = stand_in.root / "files"
		runner = web_run.PageRunner(stand_in.folder, "game.html", stand_in.browser, "other", stand_in.tree / "Testing" / "web-profiles",
									poll=0.05, files=files)
		code, _, killed = web_run.run_page(runner, [], 30, stand_in.log, echo=False)
		self.assertEqual((code, killed), (0, None))
		self.assertEqual((files / "shot.png").read_bytes(), bytes(range(256)))
		self.assertIn("refused 400", runner.lines)
		self.assertFalse((stand_in.root / "escape.txt").exists())
		self.assertEqual(sorted(path.name for path in files.iterdir()), ["shot.png"])

	def test_runs_use_separate_profile_folders(self):
		stand_in = StandIn(page=0, script=None)
		runner = stand_in.runner("game.html")
		web_run.run_page(runner, [], 30, stand_in.log, echo=False)
		web_run.run_page(runner, [], 30, stand_in.log, echo=False)
		first, second = stand_in.visits()
		self.assertNotEqual(first["profile"], second["profile"])
		self.assertIn("visits 1", runner.lines)

	def test_a_reload_keeps_the_profile(self):
		stand_in = StandIn(page=0, script=None)
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.tree), "--page", "game.html", "--reload", "--timeout", "30",
								 "--log", str(stand_in.log)])
		self.assertEqual(code, 0)
		first, second = stand_in.visits()
		self.assertEqual(first["profile"], second["profile"])
		self.assertNotIn("reload=1", first["url"])
		self.assertIn("reload=1", second["url"])
		self.assertEqual(first["url"].split("/")[2], second["url"].split("/")[2])
		self.assertIn(b"visits 2", stand_in.log.read_bytes())

	def test_pages_open_in_turn_on_one_profile(self):
		stand_in = StandIn(page=0, script=None)
		(stand_in.folder / "other.html").write_text(PAGE, encoding="utf-8")
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.tree), "--page", "game.html", "--then", "other.html", "--reload", "--timeout", "30",
								 "--log", str(stand_in.log)])
		self.assertEqual(code, 0)
		visits = stand_in.visits()
		self.assertEqual([urllib.parse.urlsplit(visit["url"]).path for visit in visits], ["/game.html", "/other.html", "/game.html"])
		self.assertEqual(len({visit["profile"] for visit in visits}), 1)
		self.assertEqual(len({urllib.parse.urlsplit(visit["url"]).netloc for visit in visits}), 1)
		self.assertEqual(["reload=1" in visit["url"] for visit in visits], [False, True, True])
		logged = stand_in.log.read_bytes()
		self.assertEqual(logged.count(b"[web_run] open "), 3)
		self.assertLess(logged.index(b"[web_run] open other.html"), logged.index(b"visits 2"))
		self.assertFalse(Path(visits[0]["profile"]).exists())

	def test_a_page_folder_comes_with_no_cache_unless_asked(self):
		for extra, expected in (([], b"cache no-cache"), (["--no-store"], b"cache no-store")):
			stand_in = StandIn(page=0, script=None)
			with stand_in.as_browser():
				code = web_run.main([str(stand_in.tree), "--page", "game.html", "--timeout", "30", "--log", str(stand_in.log)] + extra)
			self.assertEqual(code, 0)
			self.assertIn(expected, stand_in.log.read_bytes())
		stand_in = StandIn([["A", [["Passes", "ok"]]]])
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.tree), "--timeout", "30", "--log", str(stand_in.log)])
		self.assertEqual(code, 0)
		self.assertIn(b"cache no-store", stand_in.log.read_bytes())

	def test_a_missing_next_page_opens_nothing(self):
		stand_in = StandIn(page=0, script=None)
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.tree), "--page", "game.html", "--then", "missing.html", "--timeout", "30",
								 "--log", str(stand_in.log)])
		self.assertEqual(code, 1)
		self.assertEqual(stand_in.visits(), [])

	def test_a_page_folder_gets_no_file_from_a_run(self):
		stand_in = StandIn(page=0, script=None)
		game = stand_in.root / "Game"
		game.mkdir()
		(game / web_run.SUITE_PAGE).write_text(PAGE, encoding="utf-8")
		with stand_in.as_browser():
			code = web_run.main([str(game), "--timeout", "30", "--log", str(stand_in.log)])
		self.assertEqual(code, 0)
		self.assertEqual([path.name for path in game.iterdir()], [web_run.SUITE_PAGE])
		self.assertEqual(Path(stand_in.visits()[0]["profile"]).parent, stand_in.log.resolve().parent / "web-profiles")

	def test_a_foreign_browser_process_is_left_running(self):
		stand_in = StandIn(page="hang", script=None)
		foreign_profile = stand_in.root / "foreign"
		foreign_profile.mkdir()
		server_folder = stand_in.root / "foreign-site"
		server_folder.mkdir()
		(server_folder / "index.html").write_text(PAGE, encoding="utf-8")
		sink = web_run.Sink()
		server = web_run.serve(server_folder, sink)
		foreign = subprocess.Popen(stand_in.browser + [f"--user-data-dir={foreign_profile}",
													   web_run.page_url(server.server_address[1], "index.html", [])])
		try:
			web_run.run_page(stand_in.runner("game.html"), [], 2, stand_in.log, echo=False)
			self.assertIsNone(foreign.poll())
		finally:
			foreign.kill()
			foreign.wait()
			server.shutdown()
			server.server_close()


class SuiteTest(unittest.TestCase):

	def test_crash_fails_its_test_and_rest_run_in_new_page(self):
		stand_in = StandIn([["A", [["Before", "ok"], ["Crashes", "crash"], ["After", "ok"]]], ["B", [["Later", "ok"]]]])
		runner = stand_in.runner()
		declared = web_run.list_tests(runner, 30, stand_in.log)
		self.assertEqual(declared, ["A.Before", "A.Crashes", "A.After", "B.Later"])
		results, problems = run_suite.run_whole(None, None, declared, declared, [""], 30, stand_in.log, False,
												launch=lambda arguments, part: runner(arguments, part, stand_in.log, 30, False))
		self.assertEqual(verdicts(results), {"A.Before": "OK", "A.Crashes": "FAILED", "A.After": "OK", "B.Later": "OK"})
		self.assertEqual(results["A.Crashes"].note, "crashed, no exit code")
		self.assertEqual(problems, [])
		pages = [visit for visit in stand_in.visits() if "list_tests" not in visit["url"]]
		self.assertEqual(len(pages), 2)
		self.assertNotIn("A.Before", pages[1]["url"])
		self.assertIn("B.%2A", pages[1]["url"])

	def test_the_suite_reports_through_main(self):
		stand_in = StandIn([["A", [["Passes", "ok"], ["Fails", "fail"]]]])
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.tree), "--timeout", "30", "--log", str(stand_in.log)])
		self.assertEqual(code, 1)
		self.assertIn(b"[  FAILED  ] A.Fails", stand_in.log.read_bytes())

	def test_a_failed_listing_shows_the_browser_output(self):
		stand_in = StandIn([["A", [["Passes", "ok"]]]], page="exits")
		with stand_in.as_browser(), contextlib.redirect_stdout(io.StringIO()) as printed:
			code = web_run.main([str(stand_in.tree), "--timeout", "30", "--log", str(stand_in.log)])
		self.assertEqual(code, 1)
		self.assertIn(f"{web_run.SUITE_SCRIPT} won't list its tests (browser exited (exit 7))\n  starting\n  FATAL: No usable sandbox!\n",
					  printed.getvalue())


class LaunchTest(unittest.TestCase):

	def test_the_software_adapter_reaches_chrome_only(self):
		chrome = web_run.launch_command(["chrome"], "chromium", "profile", "url", False, software=True)
		self.assertEqual(chrome[-4:], web_run.SOFTWARE_ADAPTER_FLAGS + ["url"])
		plain = web_run.launch_command(["chrome"], "chromium", "profile", "url", False)
		firefox = web_run.launch_command(["firefox"], "firefox", "profile", "url", False, software=True)
		for command in (plain, firefox):
			self.assertFalse(set(web_run.SOFTWARE_ADAPTER_FLAGS) & set(command))

	def test_headed_chrome_drops_the_network_sandbox(self):
		with mock.patch.object(web_run.toolchain, "HOST_IS_WINDOWS", True):
			headed = web_run.launch_command(["chrome"], "chromium", "profile", "url", True)
			headless = web_run.launch_command(["chrome"], "chromium", "profile", "url", False)
		self.assertIn("--disable-features=CalculateNativeWinOcclusion,NetworkServiceSandbox", headed)
		self.assertIn("--disable-features=CalculateNativeWinOcclusion", headless)
		for command in (headed, headless):
			self.assertEqual(sum(flag.startswith("--disable-features=") for flag in command), 1)

	def test_extra_switches_come_before_the_address(self):
		for kind in ("chromium", "firefox", "other"):
			command = web_run.launch_command(["browser"], kind, "profile", "url", False, extra=["--disable-gpu"])
			self.assertEqual(command[-2:], ["--disable-gpu", "url"], kind)

	def test_macos_app_bundle_and_fetched_chrome_resolve(self):
		root = Path(tempfile.mkdtemp())
		bundle = root / "Custom Browser.app"
		executable = bundle / "Contents" / "MacOS" / "RealBinary"
		executable.parent.mkdir(parents=True)
		executable.write_bytes(b"bin")
		(bundle / "Contents" / "Info.plist").write_text(
			'<?xml version="1.0" encoding="UTF-8"?>\n'
			'<plist version="1.0"><dict><key>CFBundleExecutable</key><string>RealBinary</string></dict></plist>\n',
			encoding="utf-8",
		)
		command, kind = web_run.find_browser(str(bundle))
		self.assertEqual(command, [str(executable)])
		self.assertEqual(kind, "chromium")

		versions = root / "WebVersions.json"
		versions.write_text(json.dumps({"test": {"chrome": {"version": "158.0.8127.107"}}}), encoding="utf-8")
		cft = root / "chrome" / "158.0.8127.107" / "Google Chrome for Testing.app" / "Contents" / "MacOS" / "Google Chrome for Testing"
		cft.parent.mkdir(parents=True)
		cft.write_bytes(b"cft")
		with mock.patch.object(web_run.toolchain, "HOST_IS_WINDOWS", False), mock.patch.object(web_run.toolchain, "HOST_IS_MACOS", True):
			self.assertEqual(web_run.fetched_chrome(root, versions), cft)


class ServerTest(unittest.TestCase):

	def origin(self, options, sink=None):
		root = Path(tempfile.mkdtemp())
		(root / "index.html").write_text(PAGE, encoding="utf-8")
		(root / "Game.wasm").write_bytes(b"\0asm\1\0\0\0")
		(root / "Content.slpak").write_bytes(b"pak")
		server = web_run.serve(root, sink or web_run.Sink(), options=options)
		self.addCleanup(server.server_close)
		self.addCleanup(server.shutdown)
		return f"http://127.0.0.1:{server.server_address[1]}/"

	def test_a_path_stalls_once_after_its_first_bytes(self):
		origin = self.origin(web_run.ServerOptions(stall=(".slpak", 1, 0.5)))
		started = time.monotonic()
		self.assertEqual(urllib.request.urlopen(origin + "Content.slpak").read(), b"pak")
		self.assertGreaterEqual(time.monotonic() - started, 0.5)
		started = time.monotonic()
		self.assertEqual(urllib.request.urlopen(origin + "Content.slpak").read(), b"pak")
		self.assertLess(time.monotonic() - started, 0.5)

	def test_a_cut_path_ends_early_once_with_no_length(self):
		origin = self.origin(web_run.ServerOptions(cut=(".slpak", 2)))
		response = urllib.request.urlopen(origin + "Content.slpak")
		self.assertIsNone(response.headers.get("Content-Length"))
		self.assertEqual(response.read(), b"pa")
		self.assertEqual(urllib.request.urlopen(origin + "Content.slpak").read(), b"pak")

	def test_an_encoded_path_comes_gzipped_with_no_length(self):
		origin = self.origin(web_run.ServerOptions(encode=".wasm"))
		response = urllib.request.urlopen(origin + "Game.wasm")
		self.assertEqual(response.headers.get("Content-Encoding"), "gzip")
		self.assertIsNone(response.headers.get("Content-Length"))
		self.assertEqual(gzip.decompress(response.read()), b"\0asm\1\0\0\0")
		self.assertIsNone(urllib.request.urlopen(origin + "Content.slpak").headers.get("Content-Encoding"))

	def test_each_request_is_logged_with_its_status(self):
		sink = web_run.Sink()
		origin = self.origin(web_run.ServerOptions(fail_once=".slpak", log_requests=True), sink)
		for name in ("Content.slpak", "Content.slpak", "Missing.slpak"):
			with contextlib.suppress(urllib.error.HTTPError):
				urllib.request.urlopen(origin + name).read()
		self.assertEqual([sink.events.get(timeout=5) for _ in range(3)],
						 [("lines", "[web_run] GET Content.slpak 503"), ("lines", "[web_run] GET Content.slpak 200"),
						  ("lines", "[web_run] GET Missing.slpak 404")])
		self.assertTrue(sink.events.empty())

	def test_the_cache_header_comes_from_the_options(self):
		for options, expected in ((web_run.ServerOptions(), "no-store"), (web_run.ServerOptions(cache_control="no-cache"), "no-cache")):
			origin = self.origin(options)
			for name in ("index.html", "Content.slpak"):
				self.assertEqual(urllib.request.urlopen(origin + name).headers.get("Cache-Control"), expected, name)

	def test_requests_are_not_logged_unless_asked(self):
		sink = web_run.Sink()
		origin = self.origin(web_run.ServerOptions(), sink)
		urllib.request.urlopen(origin + "Content.slpak").read()
		self.assertTrue(sink.events.empty())

	def test_a_stall_value_parses(self):
		self.assertEqual(web_run.stall_option(".slpak:65536:25"), (".slpak", 65536, 25.0))
		with self.assertRaises(ValueError):
			web_run.stall_option(".slpak:65536")

	def test_a_cut_value_parses(self):
		self.assertEqual(web_run.cut_option(".slpak:65536"), (".slpak", 65536))
		with self.assertRaises(ValueError):
			web_run.cut_option(".slpak")

	def test_a_plain_server_sends_no_isolation_header(self):
		origin = self.origin(web_run.ServerOptions(isolation=False))
		for name in ("index.html", "Game.wasm"):
			response = urllib.request.urlopen(origin + name)
			for header in ("Cross-Origin-Opener-Policy", "Cross-Origin-Embedder-Policy", "Cross-Origin-Resource-Policy"):
				self.assertIsNone(response.headers.get(header), name)

	def test_the_module_can_come_with_another_type(self):
		origin = self.origin(web_run.ServerOptions(wasm_type="application/octet-stream"))
		module = urllib.request.urlopen(origin + "Game.wasm")
		self.assertEqual(module.headers.get("Content-Type"), "application/octet-stream")
		self.assertEqual(module.headers.get("Cross-Origin-Embedder-Policy"), "require-corp")
		self.assertEqual(urllib.request.urlopen(origin + "index.html").headers.get("Content-Type"), web_run.TYPES[".html"])

	def test_a_path_fails_once(self):
		origin = self.origin(web_run.ServerOptions(fail_once=".slpak"))
		with self.assertRaises(urllib.error.HTTPError) as caught:
			urllib.request.urlopen(origin + "Content.slpak")
		self.assertEqual(caught.exception.code, 503)
		self.assertEqual(urllib.request.urlopen(origin + "Content.slpak").read(), b"pak")
		self.assertEqual(urllib.request.urlopen(origin + "Game.wasm").read()[:4], b"\0asm")

	def test_a_plain_server_reaches_the_page_through_main(self):
		stand_in = StandIn(page=0, script=None)
		with stand_in.as_browser():
			code = web_run.main([str(stand_in.folder), "--page", "game.html", "--no-isolation", "--timeout", "30", "--log", str(stand_in.log)])
		self.assertEqual(code, 0)
		self.assertIn(b'headers {"Cross-Origin-Embedder-Policy": null, "Cross-Origin-Opener-Policy": null}', stand_in.log.read_bytes())

	def test_a_leveled_log_line_reaches_the_reader_as_its_text(self):
		self.assertEqual(web_run.without_level("info [ RUN      ] A.B"), "[ RUN      ] A.B")
		self.assertEqual(web_run.without_level("warn [Game] careful"), "[Game] careful")
		self.assertEqual(web_run.without_level("[ RUN      ] A.B"), "[ RUN      ] A.B")
		self.assertEqual(web_run.without_level("information is plain"), "information is plain")
		self.assertEqual(web_run.without_level("error"), "error")
		sink = web_run.Sink()
		root = Path(tempfile.mkdtemp())
		server = web_run.serve(root, sink)
		self.addCleanup(server.server_close)
		self.addCleanup(server.shutdown)
		urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{server.server_address[1]}/log", data=b"info first\nfatal second",
													  method="POST")).read()
		self.assertEqual(sink.events.get(timeout=5), ("lines", "first\nsecond"))


class DataTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.folder = self.root / "build-web-static" / "bin"
		self.folder.mkdir(parents=True)
		(self.folder / web_run.SUITE_SCRIPT).write_text("module", encoding="utf-8")
		(self.folder / "Packages").mkdir()
		(self.folder / "Packages" / "package.json").write_text("{}", encoding="utf-8")
		self.checkout = self.root / "checkout"
		(self.checkout / "Source").mkdir(parents=True)
		(self.checkout / "LICENSE.txt").write_text("license", encoding="utf-8")
		(self.checkout / "Source" / "Main.cpp").write_text("int main() {}", encoding="utf-8")

	def test_the_suite_reads_the_tree_and_the_checkout(self):
		mounts = [mount for _, mount in web_run.data_inputs(self.folder, self.checkout)]
		self.assertEqual(mounts, ["/shalltear/bin", "/shalltear/LICENSE.txt", "/shalltear/Source"])

	def test_the_digest_follows_a_file_and_skips_the_module(self):
		pairs = web_run.data_inputs(self.folder, self.checkout)
		first = web_run.data_digest(pairs)
		(self.folder / web_run.SUITE_SCRIPT).write_text("another module", encoding="utf-8")
		(self.folder / f"{web_run.DATA_NAME}.data").write_bytes(b"packed")
		self.assertEqual(web_run.data_digest(pairs), first)
		(self.checkout / "Source" / "Main.cpp").write_text("int main() { return 1; }", encoding="utf-8")
		self.assertNotEqual(web_run.data_digest(pairs), first)

	def test_a_packed_tree_is_not_packed_again(self):
		digest = web_run.data_digest(web_run.data_inputs(self.folder, self.checkout))
		for suffix, text in ((".data", "packed"), (".js", "loader"), (".digest", digest + "\n")):
			(self.folder / f"{web_run.DATA_NAME}{suffix}").write_text(text, encoding="utf-8")
		missing = self.root / "no-web-tools"
		self.assertFalse(web_run.pack_data(self.folder, self.checkout, say=None, web_dir=missing))

	def test_a_changed_tree_needs_the_web_tools(self):
		missing = self.root / "no-web-tools"
		versions = self.root / "WebVersions.json"
		versions.write_text(json.dumps({"emscripten": {"version": "1.0.0"}, "python": {"version": "3.0.0"}}), encoding="utf-8")
		with self.assertRaises(web_run.RunError) as raised:
			web_run.pack_data(self.folder, self.checkout, say=None, web_dir=missing, versions_path=versions)
		self.assertIn("fetch_prebuilt.py --toolchain --web", str(raised.exception))


class ShaderCookTest(unittest.TestCase):

	def setUp(self):
		self.checkout = Path(tempfile.mkdtemp())
		self.folder = self.checkout / "build-web-static" / "bin"
		self.folder.mkdir(parents=True)
		self.stamp(self.folder.parent, "aaaa")
		self.shader = self.checkout / "EngineAssets" / "Shaders" / "Lit.hlsl"
		self.shader.parent.mkdir(parents=True)
		self.shader.write_text("float4 main() : SV_Target { return 1; }", encoding="utf-8")
		self.commands, self.answer = [], (0, "skipped engine://Shaders/Wire.hlsl (no WGSL form)\ncooked 1 shader(s) into x (1 skipped, 4 bytes)\n")
		self.said = []

	def stamp(self, tree, commit):
		(tree / "CMakePackage").mkdir(parents=True, exist_ok=True)
		(tree / "CMakePackage" / "ShalltearConfig.cmake").write_text(f'set(SHALLTEAR_GIT_COMMIT "{commit}")\n', encoding="utf-8")

	def host(self, name, commit):
		tree = self.checkout / name
		(tree / "bin").mkdir(parents=True)
		(tree / "bin" / f"ShalltearTests{web_run.toolchain.EXE}").write_bytes(b"binary")
		self.stamp(tree, commit)

	def run_cook(self, command, **kwargs):
		self.commands.append((command, kwargs["cwd"]))
		code, output = self.answer
		if code == 0:
			Path(command[2]).write_bytes(b"shaders")
		return subprocess.CompletedProcess(command, code, output, "")

	def cook(self, trees=("build-static-release", "build")):
		with mock.patch.object(web_run.subprocess, "run", self.run_cook):
			return web_run.cook_shaders(self.folder, self.checkout, say=self.said.append, trees=trees)

	def test_a_host_at_another_commit_is_refused(self):
		self.host("build", "bbbb")
		with self.assertRaises(web_run.RunError) as raised:
			self.cook()
		self.assertEqual(self.commands, [])
		self.assertIn("to cook the suite's shaders", str(raised.exception))

	def test_shaders_cooked_earlier_serve_without_a_host(self):
		self.host("build", "bbbb")
		(self.folder / web_run.SHADER_FILE).write_bytes(b"shaders")
		self.assertFalse(self.cook())
		self.assertEqual(self.commands, [])
		self.assertIn("using the shaders cooked earlier", self.said[0])

	def test_the_preferred_tree_at_the_commit_cooks(self):
		self.host("build-static-release", "aaaa")
		self.host("build", "aaaa")
		self.assertTrue(self.cook())
		(command, cwd), = self.commands
		self.assertEqual(Path(command[0]).parent.parent.name, "build-static-release")
		self.assertEqual(command[1:], [web_run.COOK_SHADERS_FLAG, str((self.folder / web_run.SHADER_FILE).resolve())])
		self.assertEqual(cwd, self.folder.parent / "Testing" / "shader-cook")
		self.assertEqual(len(self.said), 2)
		self.assertEqual(self.said[0], "skipped engine://Shaders/Wire.hlsl (no WGSL form)")
		self.assertTrue(self.said[1].startswith("cooked 1 shader(s) into x (1 skipped, 4 bytes) in "))

	def test_cook_runs_again_after_a_shader_change(self):
		self.host("build", "aaaa")
		self.assertTrue(self.cook())
		self.assertFalse(self.cook())
		self.shader.write_text("float4 main() : SV_Target { return 0.5; }", encoding="utf-8")
		self.assertTrue(self.cook())
		self.assertEqual(len(self.commands), 2)

	def test_a_failed_cook_shows_its_output(self):
		self.host("build", "aaaa")
		self.answer = (5, "test shaders weren't written: no shader\n")
		with self.assertRaises(web_run.RunError) as raised:
			self.cook()
		self.assertIn("exit 5", str(raised.exception))
		self.assertIn("test shaders weren't written: no shader", str(raised.exception))
		self.assertFalse((self.folder / f"{web_run.SHADER_FILE}.digest").exists())


if __name__ == "__main__":
	unittest.main()
