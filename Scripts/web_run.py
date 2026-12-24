#!/usr/bin/env python3
"""Run a web tree's suite (or any page of a folder) in a browser, headless on a new profile, resuming past crashes
"""

import argparse
import base64
import collections
import contextlib
import fnmatch
import gzip
import hashlib
import http.server
import itertools
import json
import os
import plistlib
import queue
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
from pathlib import Path

import android_run
import rebuild_all
import run_suite
import toolchain
import verify

ROOT_DIR = Path(__file__).resolve().parent.parent
WEB_DIR = ROOT_DIR / "External" / "Prebuilt" / "web"
VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "WebVersions.json"
SUITE_SCRIPT = "ShalltearTests.js"
SUITE_PAGE = "index.html"
DATA_NAME = "ShalltearTestsData"
# checkout's mount in a page (tree's bin at /shalltear/bin)
DATA_ROOT = "/shalltear"
DATA_EXCLUDED = ("*/ShalltearTests.js", "*/ShalltearTests.wasm", f"*/{DATA_NAME}.*", f"*/{SUITE_PAGE}", "*/__pycache__/*",
				 "*.pyc")
DEFAULT_TIMEOUT = 600
POLL_SECONDS = 0.25
START_TIMEOUT = 120
FETCH_HINT = "python Scripts/fetch_prebuilt.py --web-test"
SHADER_FILE = "ShalltearTestShaders.slprebuilt"
COOK_SHADERS_FLAG = "--shalltear-cook-test-shaders"
COOK_TIMEOUT = 1800
FILE_NAME = re.compile(r"[A-Za-z0-9_][A-Za-z0-9._-]*")
SHADER_INPUTS =("EngineAssets/Shaders", "Source/Tests/Fixtures/Graphics", "CMake/Toolchains/WebVersions.json")
HOST_TREES = (
	("build-static-release", "build-static", "build-release", "build") if toolchain.HOST_IS_WINDOWS else
	("build-macos-static-release", "build-macos-static", "build-macos-release", "build-macos") if toolchain.HOST_IS_MACOS else
	("build-linux-static-release", "build-linux-static", "build-linux-release", "build-linux")
)

TYPES = {
	".html": "text/html",
	".js": "text/javascript",
	".mjs": "text/javascript",
	".wasm": "application/wasm",
	".json": "application/json",
	".css": "text/css",
}

INSTALLED = {
	"chrome": [Path(r"C:\Program Files\Google\Chrome\Application\chrome.exe"), Path("/usr/bin/google-chrome"),
			   Path("/opt/google/chrome/chrome"), Path("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome")],
	"edge": [Path(r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"), Path("/usr/bin/microsoft-edge"),
			 Path("/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge")],
	"firefox": [Path(r"C:\Program Files\Mozilla Firefox\firefox.exe"), Path("/usr/bin/firefox"),
				Path("/Applications/Firefox.app/Contents/MacOS/firefox")],
}
CHROMIUM_FLAGS = ["--no-first-run", "--no-default-browser-check", "--disable-extensions", "--disable-background-networking",
				  "--disable-component-update", "--disable-sync", "--mute-audio", "--autoplay-policy=no-user-gesture-required",
				  "--disable-renderer-backgrounding", "--disable-background-timer-throttling", "--disable-backgrounding-occluded-windows"]
CHROMIUM_FEATURES_OFF = ("CalculateNativeWinOcclusion",)
# network service sandbox crashed on a separate desktop
DESKTOP_FEATURES_OFF = ("NetworkServiceSandbox",)
SOFTWARE_ADAPTER_FLAGS =["--enable-unsafe-swiftshader", "--use-webgpu-adapter=swiftshader", "--enable-unsafe-webgpu"]
# animation frames for a window on a desktop nobody sees
FIREFOX_PREFS = (("widget.windows.window_occlusion_tracking.enabled", "false"), ("browser.shell.checkDefaultBrowser", "false"),
				 ("datareporting.policy.dataSubmissionEnabled", "false"), ("toolkit.telemetry.reportingpolicy.firstRun", "false"),
				 ("browser.startup.homepage_override.mstone", '"ignore"'), ("app.update.disabledForTesting", "true"),
				 ("browser.aboutwelcome.enabled", "false"), ("media.autoplay.default", "0"))


class RunError(Exception):
	pass


def resolve_app_bundle_executable(bundle):
	plist = bundle / "Contents" / "Info.plist"
	if plist.is_file():
		try:
			executable = plistlib.loads(plist.read_bytes()).get("CFBundleExecutable")
			if executable:
				candidate = bundle / "Contents" / "MacOS" / executable
				if candidate.is_file():
					return candidate
		except (OSError, ValueError):
			pass
	candidate = bundle / "Contents" / "MacOS" / bundle.stem
	return candidate if candidate.is_file() else None


def fetched_chrome(web_dir=WEB_DIR, versions_path=VERSIONS_PATH):
	try:
		version = json.loads(Path(versions_path).read_text(encoding="utf-8"))["test"]["chrome"]["version"]
	except (OSError, KeyError, ValueError):
		return None
	relative = (
		"chrome.exe" if toolchain.HOST_IS_WINDOWS else
		"Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing" if toolchain.HOST_IS_MACOS else
		"chrome"
	)
	binary = Path(web_dir) / "chrome" / version / relative
	return binary if binary.is_file() else None


def find_browser(name, web_dir=WEB_DIR, versions_path=VERSIONS_PATH):
	if name in (None, "cft"):
		binary = fetched_chrome(web_dir, versions_path)
		if binary:
			return [str(binary)], "chromium"
		if name == "cft":
			raise RunError(f"Chrome for Testing isn't fetched. Run {FETCH_HINT}")
		name = "chrome"
	if name in INSTALLED:
		for candidate in INSTALLED[name]:
			if candidate.is_file():
				return [str(candidate)], "firefox" if name == "firefox" else "chromium"
		found = shutil.which(name)
		if found:
			return [found], "firefox" if name == "firefox" else "chromium"
		raise RunError(f"{name} isn't installed on this machine")
	path = Path(name)
	if path.is_dir() and path.suffix.lower() == ".app":
		resolved = resolve_app_bundle_executable(path)
		if resolved:
			path = resolved
	if not path.is_file():
		raise RunError(f"no browser named or found at '{name}'")
	kind = "firefox" if "firefox" in path.name.lower() else "chromium" if path.suffix.lower() in ("", ".exe") else "other"
	return [str(path)], kind


def emscripten_tools(web_dir=WEB_DIR, versions_path=VERSIONS_PATH):
	versions = json.loads(Path(versions_path).read_text(encoding="utf-8"))
	root = Path(web_dir) / "emscripten" / versions["emscripten"]["version"] / "emscripten"
	if toolchain.HOST_IS_WINDOWS:
		return root, Path(web_dir) / "python" / versions["python"]["version"] / "python.exe"
	return root, Path(sys.executable)


def data_inputs(folder, checkout=ROOT_DIR):
	pairs = [(Path(folder), f"{DATA_ROOT}/bin")]
	for relative in android_run.CHECKOUT_PATHS:
		source = Path(checkout) / relative
		if source.exists():
			pairs.append((source, f"{DATA_ROOT}/{relative}"))
	return pairs


def data_excluded(path):
	return any(fnmatch.fnmatch(str(path), pattern) for pattern in DATA_EXCLUDED)


def data_digest(pairs):
	digest = hashlib.sha256()
	for source, mount in pairs:
		files = [source] if source.is_file() else sorted(path for path in source.rglob("*") if path.is_file())
		for path in files:
			if data_excluded(path):
				continue
			status = path.stat()
			relative = path.relative_to(source).as_posix() if path != source else ""
			digest.update(f"{mount}|{relative}|{status.st_size}|{status.st_mtime_ns}\n".encode("utf-8"))
	return digest.hexdigest()


def pack_data(folder, checkout=ROOT_DIR, say=print, web_dir=WEB_DIR, versions_path=VERSIONS_PATH):
	folder = Path(folder)
	pairs = data_inputs(folder, checkout)
	digest = data_digest(pairs)
	data, script, stamp = (folder / f"{DATA_NAME}{suffix}" for suffix in (".data", ".js", ".digest"))
	if data.is_file() and script.is_file() and stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == digest:
		return False
	root, python = emscripten_tools(web_dir, versions_path)
	packager = root / "tools" / "file_packager.py"
	if not packager.is_file() or not python.is_file():
		raise RunError("Emscripten isn't fetched. Run python Scripts/fetch_prebuilt.py --toolchain --web")
	stamp.unlink(missing_ok=True)
	command = [str(python), str(packager), str(data), "--preload", *(f"{source}@{mount}" for source, mount in pairs),
			   "--exclude", *DATA_EXCLUDED, f"--js-output={script}", "--no-node", "--quiet"]
	started = time.monotonic()
	result = subprocess.run(command, capture_output=True, text=True, errors="replace",
							env=dict(os.environ, EM_CONFIG=str(root / ".emscripten")))
	if result.returncode != 0 or not data.is_file() or not script.is_file():
		raise RunError(f"the suite's files didn't pack:\n{(result.stdout + result.stderr).strip()}")
	stamp.write_text(digest + "\n", encoding="utf-8")
	say(f"packed the suite's files: {data.stat().st_size / 1e6:.0f} MB in {time.monotonic() - started:.0f} s")
	return True


def shader_host(tree, checkout=ROOT_DIR, trees=HOST_TREES):
	commit = rebuild_all.stamped_commit(Path(tree))
	for name in trees if commit else ():
		binary = Path(checkout) / name / "bin" / f"ShalltearTests{toolchain.EXE}"
		if binary.is_file() and rebuild_all.stamped_commit(Path(checkout) / name) == commit:
			return binary
	return None


def cook_shaders(folder, checkout=ROOT_DIR, say=print, trees=HOST_TREES, timeout=COOK_TIMEOUT):
	folder = Path(folder)
	host = shader_host(folder.parent, checkout, trees)
	shaders, stamp = folder / SHADER_FILE, folder / f"{SHADER_FILE}.digest"
	if host is None:
		if not shaders.is_file():
			raise RunError(f"no desktop test binary at this tree's commit ({', '.join(trees)}) to cook the suite's shaders. "
						   "Build one of those trees")
		say(f"no desktop test binary at this tree's commit ({', '.join(trees)}), using the shaders cooked earlier")
		return False
	digest = data_digest([(host, "host")] + [(Path(checkout) / relative, relative) for relative in SHADER_INPUTS])
	if shaders.is_file() and stamp.is_file() and stamp.read_text(encoding="utf-8").strip() == digest:
		return False
	stamp.unlink(missing_ok=True)
	work = folder.parent / "Testing" / "shader-cook"
	work.mkdir(parents=True, exist_ok=True)
	started = time.monotonic()
	try:
		result = subprocess.run([str(host), COOK_SHADERS_FLAG, str(shaders.resolve())], cwd=work, capture_output=True, text=True,
								errors="replace", timeout=timeout)
	except subprocess.TimeoutExpired:
		raise RunError(f"test shaders didn't cook in {timeout} s ({host})")
	output = (result.stdout + result.stderr).strip()
	if result.returncode != 0 or not shaders.is_file():
		raise RunError(f"test shaders didn't cook ({host}, exit {result.returncode}):\n{output}")
	stamp.write_text(digest + "\n", encoding="utf-8")
	lines = output.splitlines() or ["cooked the test shaders"]
	for line in lines[:-1]:
		if line.startswith("skipped "):
			say(line)
	say(f"{lines[-1]} in {time.monotonic() - started:.0f} s ({host.parent.parent.name})")
	return True


def prepare_suite(folder):
	cook_shaders(folder)
	pack_data(folder)


# log=1: player's log + exit code posted, reload=1: 2nd run, same profile
def page_url(port, page, arguments, reloaded=False):
	query = {"log": "1", "args": " ".join(arguments)} if arguments else {"log": "1"}
	if reloaded:
		query["reload"] = "1"
	return f"http://127.0.0.1:{port}/{page}?" + urllib.parse.urlencode(query, quote_via=urllib.parse.quote)


def launch_command(browser, kind, profile, url, headed, software=False, extra=()):
	if kind == "firefox":
		return browser + ([] if headed else ["-headless"]) + ["-no-remote", "-profile", str(profile)] + list(extra) + [url]
	if kind == "chromium":
		off = CHROMIUM_FEATURES_OFF + (DESKTOP_FEATURES_OFF if headed and toolchain.HOST_IS_WINDOWS else ())
		return (browser + ([] if headed else ["--headless=new"]) + [f"--user-data-dir={profile}"] + CHROMIUM_FLAGS +
				[f"--disable-features={','.join(off)}"] + (SOFTWARE_ADAPTER_FLAGS if software else []) + list(extra) + [url])
	return browser + [f"--user-data-dir={profile}"] + list(extra) + [url]


def prepare_profile(kind, profile):
	if kind == "firefox":
		(Path(profile) / "user.js").write_text("".join(f'user_pref("{name}", {value});\n' for name, value in FIREFOX_PREFS),
											   encoding="utf-8")


if toolchain.HOST_IS_WINDOWS:
	import ctypes
	from ctypes import wintypes

	class _StartupInfo(ctypes.Structure):
		_fields_ = [("cb", wintypes.DWORD), ("lpReserved", wintypes.LPWSTR), ("lpDesktop", wintypes.LPWSTR),
					("lpTitle", wintypes.LPWSTR), ("dwX", wintypes.DWORD), ("dwY", wintypes.DWORD),
					("dwXSize", wintypes.DWORD), ("dwYSize", wintypes.DWORD), ("dwXCountChars", wintypes.DWORD),
					("dwYCountChars", wintypes.DWORD), ("dwFillAttribute", wintypes.DWORD), ("dwFlags", wintypes.DWORD),
					("wShowWindow", wintypes.WORD), ("cbReserved2", wintypes.WORD), ("lpReserved2", ctypes.c_void_p),
					("hStdInput", wintypes.HANDLE), ("hStdOutput", wintypes.HANDLE), ("hStdError", wintypes.HANDLE)]

	class _ProcessInformation(ctypes.Structure):
		_fields_ = [("hProcess", wintypes.HANDLE), ("hThread", wintypes.HANDLE), ("dwProcessId", wintypes.DWORD),
					("dwThreadId", wintypes.DWORD)]


# separate desktop: no browser window on user's screen/in focus
class DesktopProcess:

	GENERIC_ALL = 0x10000000
	WAIT_TIMEOUT = 0x102
	INFINITE = 0xFFFFFFFF

	def __init__(self, command, desktop):
		self.args = command
		self.returncode = None
		self._user32 = ctypes.WinDLL("user32", use_last_error=True)
		self._kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
		self._user32.CreateDesktopW.restype = wintypes.HANDLE
		self._user32.CreateDesktopW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_void_p, wintypes.DWORD,
												wintypes.DWORD, ctypes.c_void_p]
		self._user32.CloseDesktop.argtypes = [wintypes.HANDLE]
		self._kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
		self._kernel32.WaitForSingleObject.restype = wintypes.DWORD
		self._kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
		self._kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
		self._desktop = self._user32.CreateDesktopW(desktop, None, None, 0, self.GENERIC_ALL, None)
		if not self._desktop:
			raise RunError(f"couldn't make the desktop {desktop} (error {ctypes.get_last_error()})")
		info = _StartupInfo()
		info.cb = ctypes.sizeof(info)
		info.lpDesktop = "WinSta0\\" + desktop
		process = _ProcessInformation()
		line = ctypes.create_unicode_buffer(subprocess.list2cmdline(command))
		if not self._kernel32.CreateProcessW(None, line, None, None, False, 0, None, None, ctypes.byref(info),
											 ctypes.byref(process)):
			error = ctypes.get_last_error()
			self._user32.CloseDesktop(self._desktop)
			raise RunError(f"couldn't start {command[0]} on the desktop {desktop} (error {error})")
		self._kernel32.CloseHandle(process.hThread)
		self._process = process.hProcess
		self.pid = process.dwProcessId

	def poll(self):
		if self.returncode is None and self._kernel32.WaitForSingleObject(self._process, 0) == 0:
			code = wintypes.DWORD()
			self._kernel32.GetExitCodeProcess(self._process, ctypes.byref(code))
			self.returncode = code.value
		return self.returncode

	def wait(self, timeout=None):
		limit = self.INFINITE if timeout is None else int(timeout * 1000)
		if self.returncode is None and self._kernel32.WaitForSingleObject(self._process, limit) == self.WAIT_TIMEOUT:
			raise subprocess.TimeoutExpired(self.args, timeout)
		return self.poll()

	def close(self):
		if self._process:
			self._kernel32.CloseHandle(self._process)
			self._process = None
		if self._desktop:
			self._user32.CloseDesktop(self._desktop)
			self._desktop = None


def start_browser(command, headed, desktop, output=None):
	if headed and toolchain.HOST_IS_WINDOWS:
		return DesktopProcess(command, desktop)
	return subprocess.Popen(command, stdout=output or subprocess.DEVNULL, stderr=subprocess.STDOUT if output else subprocess.DEVNULL,
							start_new_session=not toolchain.HOST_IS_WINDOWS)


def output_excerpt(path, edge=20):
	try:
		lines = [line.rstrip() for line in path.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()]
	except OSError:
		return []
	if len(lines) <= 2 * edge:
		return lines
	return lines[:edge] + [f"... {len(lines) - 2 * edge} more line(s) in {path} ..."] + lines[-edge:]


# events in order: ("lines", text), ("exit", code), ("abort", reason)
# RFC 6455's key suffix
SOCKET_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
ECHOED_HEADERS = ("User-Agent", "X-Custom")
SESSION_SCRIPT = Path(__file__).resolve().parent / "web_session.js"
ServerOptions = collections.namedtuple("ServerOptions", "isolation wasm_type fail_once stall cut encode log_requests cache_control",
									   defaults=(True, None, None, None, None, None, False, "no-store"))
LOG_LEVELS = ("trace", "debug", "info", "warn", "error", "fatal")
SESSION_TAG = b'<script src="/test/session.js"></script>'


class Sink:

	def __init__(self):
		self.events = queue.Queue()


# page log lines: "<level> <text>", plain from suite page + loader
def without_level(line):
	word, _, rest = line.partition(" ")
	return rest if word in LOG_LEVELS and rest else line


def serve(root, sink, port=0, files=None, session=None, options=ServerOptions()):
	root = Path(root).resolve()
	failed = set()
	stalled = set()
	cut = set()

	class Handler(http.server.BaseHTTPRequestHandler):
		protocol_version = "HTTP/1.1"

		def log_message(self, *_):
			pass

		def note(self, name, status):
			if options.log_requests:
				sink.events.put(("lines", f"[web_run] GET {name} {status}"))

		def send_common(self, length, kind):
			if length is not None:
				self.send_header("Content-Length", str(length))
			self.send_header("Content-Type", kind)
			self.send_header("Cache-Control", options.cache_control)
			if options.isolation:
				self.send_header("Cross-Origin-Opener-Policy", "same-origin")
				self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
				self.send_header("Cross-Origin-Resource-Policy", "same-origin")

		def echo(self):
			query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
			data = self.rfile.read(int(self.headers.get("Content-Length", "0")))
			if "body" in query:
				data = query["body"][0].encode("utf-8")
			self.send_response(int(query.get("status", ["200"])[0]))
			self.send_common(len(data), "application/octet-stream")
			self.send_header("X-Echo-Method", self.command)
			for name in ECHOED_HEADERS:
				if name in self.headers:
					self.send_header(f"X-Echo-{name}", self.headers[name])
			self.end_headers()
			with contextlib.suppress(ConnectionError):
				self.wfile.write(data)

		def slow(self):
			query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
			chunks = int(query.get("chunks", ["4"])[0])
			size = int(query.get("bytes", ["1024"])[0])
			delay = int(query.get("delay", ["50"])[0]) / 1000
			self.send_response(200)
			self.send_header("Transfer-Encoding", "chunked")
			self.send_header("Content-Type", "application/octet-stream")
			self.send_header("Cache-Control", "no-store")
			self.end_headers()
			with contextlib.suppress(ConnectionError):
				for index in range(chunks):
					self.wfile.write(f"{size:X}\r\n".encode() + bytes([ord("a") + index % 26]) * size + b"\r\n")
					self.wfile.flush()
					time.sleep(delay)
				self.wfile.write(b"0\r\n\r\n")

		def socket_frame(self, opcode, payload):
			length = len(payload)
			if length < 126:
				head = struct.pack(">BB", 0x80 | opcode, length)
			elif length <= 0xFFFF:
				head = struct.pack(">BBH", 0x80 | opcode, 126, length)
			else:
				head = struct.pack(">BBQ", 0x80 | opcode, 127, length)
			self.wfile.write(head + payload)
			self.wfile.flush()

		def socket_echo(self):
			key = self.headers.get("Sec-WebSocket-Key", "")
			accept = base64.b64encode(hashlib.sha1((key + SOCKET_GUID).encode()).digest()).decode()
			self.send_response(101)
			self.send_header("Upgrade", "websocket")
			self.send_header("Connection", "Upgrade")
			self.send_header("Sec-WebSocket-Accept", accept)
			offered = self.headers.get("Sec-WebSocket-Protocol")
			if offered:
				self.send_header("Sec-WebSocket-Protocol", offered.split(",")[0].strip())
			self.end_headers()
			self.close_connection = True
			message = bytearray()
			kind = 1
			with contextlib.suppress(ConnectionError, struct.error):
				while True:
					first, second = struct.unpack(">BB", self.rfile.read(2))
					opcode = first & 0x0F
					length = second & 0x7F
					if length == 126:
						length = struct.unpack(">H", self.rfile.read(2))[0]
					elif length == 127:
						length = struct.unpack(">Q", self.rfile.read(8))[0]
					mask = self.rfile.read(4) if second & 0x80 else bytes(4)
					payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(self.rfile.read(length)))
					if opcode == 8:
						self.socket_frame(8, payload[:2])
						return
					if opcode == 9:
						self.socket_frame(10, payload)
						continue
					if opcode in (1, 2):
						kind = opcode
						message = bytearray()
					if opcode in (0, 1, 2):
						message += payload
						if first & 0x80:
							self.socket_frame(kind, bytes(message))

		def send_data(self, data, kind):
			self.send_response(200)
			self.send_common(len(data), kind)
			self.end_headers()
			with contextlib.suppress(ConnectionError):
				self.wfile.write(data)

		def do_GET(self):
			if session and self.path.split("?")[0] == "/test/session.json":
				self.send_data(Path(session).read_bytes(), "application/json")
				return
			if session and self.path.split("?")[0] == "/test/session.js":
				self.send_data(SESSION_SCRIPT.read_bytes(), "text/javascript")
				return
			if self.path.startswith("/test/echo"):
				self.echo()
				return
			if self.path.startswith("/test/slow"):
				self.slow()
				return
			if self.path.startswith("/test/socket") and self.headers.get("Upgrade", "").lower() == "websocket":
				self.socket_echo()
				return
			name = urllib.parse.unquote(self.path.split("?")[0]).lstrip("/") or SUITE_PAGE
			path = (root / name).resolve()
			if (root != path and root not in path.parents) or not path.is_file():
				self.note(name, 404)
				self.send_response(404)
				self.send_common(0, "text/plain")
				self.end_headers()
				return
			if options.fail_once and name.endswith(options.fail_once) and name not in failed:
				failed.add(name)
				self.note(name, 503)
				self.send_response(503)
				self.send_common(0, "text/plain")
				self.end_headers()
				return
			data = path.read_bytes()
			if session and path.suffix.lower() == ".html":
				data = data.replace(b"</body>", SESSION_TAG + b"</body>", 1)
			kind = options.wasm_type if options.wasm_type and path.suffix.lower() == ".wasm" else TYPES.get(path.suffix.lower(), "application/octet-stream")
			self.note(name, 200)
			self.send_response(200)
			if options.cut and name.endswith(options.cut[0]) and name not in cut:
				cut.add(name)
				# no length -> body ends at close
				self.send_common(None, kind)
				self.send_header("Connection", "close")
				self.end_headers()
				self.close_connection = True
				with contextlib.suppress(ConnectionError):
					self.wfile.write(data[:options.cut[1]])
				return
			if options.encode and name.endswith(options.encode):
				self.send_common(None, kind)
				self.send_header("Content-Encoding", "gzip")
				self.send_header("Transfer-Encoding", "chunked")
				self.end_headers()
				encoded = gzip.compress(data)
				with contextlib.suppress(ConnectionError):
					for at in range(0, len(encoded), 65536):
						piece = encoded[at:at + 65536]
						self.wfile.write(f"{len(piece):X}\r\n".encode() + piece + b"\r\n")
					self.wfile.write(b"0\r\n\r\n")
				return
			self.send_common(len(data), kind)
			self.end_headers()
			with contextlib.suppress(ConnectionError):
				if options.stall and name.endswith(options.stall[0]) and name not in stalled:
					stalled.add(name)
					self.wfile.write(data[:options.stall[1]])
					self.wfile.flush()
					time.sleep(options.stall[2])
					data = data[options.stall[1]:]
				self.wfile.write(data)

		def do_POST(self):
			if self.path.startswith("/test/echo"):
				self.echo()
				return
			data = self.rfile.read(int(self.headers.get("Content-Length", "0")))
			body = data.decode("utf-8", "replace")
			if self.path.startswith("/file/"):
				name = urllib.parse.unquote(self.path[len("/file/"):])
				if files is None or not FILE_NAME.fullmatch(name):
					self.send_response(400)
					self.send_common(0, "text/plain")
					self.end_headers()
					return
				Path(files).mkdir(parents=True, exist_ok=True)
				(Path(files) / name).write_bytes(data)
				sink.events.put(("lines", f"[web_run] wrote {Path(files) / name} ({len(data)} B)"))
			elif self.path == "/log":
				sink.events.put(("lines", "\n".join(without_level(line) for line in body.split("\n"))))
			elif self.path == "/exit":
				try:
					sink.events.put(("exit", int(body.strip())))
				except ValueError:
					sink.events.put(("abort", f"exit code '{body.strip()}'"))
			elif self.path == "/abort":
				sink.events.put(("abort", body.strip()))
			self.send_response(204)
			self.send_common(0, "text/plain")
			self.end_headers()

		do_PUT = do_PATCH = do_DELETE = echo

	class Server(http.server.ThreadingHTTPServer):
		daemon_threads = True

		def handle_error(self, request, client_address):
			if not isinstance(sys.exc_info()[1], ConnectionError):
				super().handle_error(request, client_address)

	server = Server(("127.0.0.1", port), Handler)
	threading.Thread(target=server.serve_forever, daemon=True).start()
	return server


# matched by profile folder (child left running by Firefox's launcher)
def processes_on(profile):
	if toolchain.HOST_IS_WINDOWS:
		query = ("Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine.Contains('"
				 + str(profile).replace("'", "''") + "') } | ForEach-Object { $_.ProcessId }")
		out = subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, text=True)
		return [int(line) for line in out.stdout.split() if line.isdigit()]
	out = subprocess.run(["pgrep", "-f", "--", str(profile)], capture_output=True, text=True)
	return [int(line) for line in out.stdout.split() if line.isdigit() and int(line) != os.getpid()]


def end_browser(process, profile):
	if process.poll() is None:
		toolchain.kill_tree(process)
		with contextlib.suppress(subprocess.TimeoutExpired):
			process.wait(timeout=15)
	for pid in processes_on(profile):
		if toolchain.HOST_IS_WINDOWS:
			subprocess.run(["taskkill", "/T", "/F", "/PID", str(pid)], capture_output=True)
		else:
			with contextlib.suppress(ProcessLookupError, PermissionError):
				os.kill(pid, 9)


class PageRunner:

	def __init__(self, folder, page, browser, kind, profiles, headed=False, poll=POLL_SECONDS, software=False, files=None, session=None,
				 options=ServerOptions(), browser_args=()):
		self.folder = Path(folder)
		self.page = page
		self.browser = browser
		self.kind = kind
		self.profiles = Path(profiles)
		self.headed = headed
		self.software = software
		self.files = files
		self.session = session
		self.options = options
		self.browser_args = tuple(browser_args)
		self.poll = poll
		self.counter = itertools.count(1)
		self.lines = []
		self.profile = None
		self.port = 0

	def new_profile(self):
		profile = self.profiles / f"{os.getpid()}-{next(self.counter)}"
		shutil.rmtree(profile, ignore_errors=True)
		profile.mkdir(parents=True)
		return profile

	def __call__(self, arguments, part, log, timeout, echo, keep_profile=None, reloaded=False):
		sink = Sink()
		# page storage scoped to its origin, port included
		server = serve(self.folder, sink, self.port if reloaded else 0, self.files, self.session, self.options)
		self.port = server.server_address[1]
		profile = keep_profile or self.new_profile()
		self.profile = profile
		url = page_url(server.server_address[1], self.page, arguments, reloaded)
		reader, self.lines = run_suite.Reader(), []
		code, killed, aborted = None, None, None
		started = last_output = time.monotonic()
		prepare_profile(self.kind, profile)
		output_path = Path(str(log) + ".browser")
		output = open(output_path, "wb")
		self.browser_lines = []
		try:
			process = start_browser(launch_command(self.browser, self.kind, profile, url, self.headed, self.software, self.browser_args), self.headed,
									f"ShalltearWeb-{profile.name}", output)
		except (OSError, RunError):
			output.close()
			server.shutdown()
			server.server_close()
			raise
		try:
			with open(part, "ab") as out, open(log, "ab") as combined:
				while True:
					try:
						kind, value = sink.events.get(timeout=self.poll)
					except queue.Empty:
						kind, value = None, None
					now = time.monotonic()
					if kind == "lines":
						last_output = now
						data = (value if value.endswith("\n") else value + "\n").encode("utf-8")
						out.write(data)
						combined.write(data)
						if echo:
							sys.stdout.buffer.write(data)
							sys.stdout.flush()
						for line in value.split("\n"):
							line = line.rstrip("\r")
							self.lines.append(line)
							reader.feed(line, now)
						continue
					if kind == "exit":
						code = value
						break
					if kind == "abort":
						aborted = value
						note = f"[web_run] page stopped: {value}\n".encode("utf-8")
						out.write(note)
						combined.write(note)
						if echo:
							sys.stdout.buffer.write(note)
							sys.stdout.flush()
						break
					if process.poll() is not None and self.kind != "firefox":
						aborted = f"browser exited ({run_suite.describe(process.returncode)})"
						output.flush()
						self.browser_lines = output_excerpt(output_path)
						header = f"page stopped: {aborted}" + (", its output:" if self.browser_lines else " with no output")
						note = "".join(f"[web_run] {line}\n" for line in [header] + self.browser_lines)
						out.write(note.encode("utf-8"))
						combined.write(note.encode("utf-8"))
						if echo:
							sys.stdout.buffer.write(note.encode("utf-8"))
							sys.stdout.flush()
						break
					begin = reader.test_started if reader.current else last_output
					limit = timeout if (reader.current or self.lines) else max(timeout, START_TIMEOUT)
					if now - begin > limit:
						killed = now - begin
						break
		finally:
			end_browser(process, profile)
			output.close()
			if isinstance(process, DesktopProcess):
				process.close()
			server.shutdown()
			server.server_close()
			if keep_profile is None and code is not None:
				shutil.rmtree(profile, ignore_errors=True)
		self.aborted = aborted
		return code, reader, killed


def run_page(runner, arguments, timeout, log, echo=True, keep_profile=None, reloaded=False):
	part = Path(str(log) + ".page")
	code, reader, killed = runner(arguments, part, log, timeout, echo, keep_profile, reloaded)
	with contextlib.suppress(OSError):
		part.unlink()
	return code, reader, killed


def list_tests(runner, timeout, log):
	code, _, killed = run_page(runner, ["--gtest_list_tests"], timeout, log, echo=False)
	return verify.parse_listing("\n".join(runner.lines)) if code == 0 and killed is None else None


def suite_folder(target):
	target = Path(target).resolve()
	return target / "bin" if (target / "bin").is_dir() else target


def stall_option(text):
	suffix, size, seconds = text.rsplit(":", 2)
	return suffix, int(size), float(seconds)


def cut_option(text):
	suffix, size = text.rsplit(":", 1)
	return suffix, int(size)


def announce(log, text):
	print(text, flush=True)
	with open(log, "ab") as combined:
		combined.write((text + "\n").encode("utf-8"))


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("target", type=Path, help="a web tree (its bin/ is served) or a folder with the page")
	parser.add_argument("--browser", help="cft (default when fetched), chrome, edge, firefox or a path")
	parser.add_argument("--filter", help="gtest filter for the suite")
	parser.add_argument("--page", default=SUITE_PAGE, help=f"page to open (default {SUITE_PAGE})")
	parser.add_argument("--args", default="", help="arguments for a page other than the suite's, split on spaces")
	parser.add_argument("--headed", action="store_true",
						help="give the browser a window (on Windows, on a separate desktop, never on the user's screen)")
	parser.add_argument("--reload", action="store_true", help="open the page again on the same profile after it ends")
	parser.add_argument("--then", action="append", default=[], metavar="PAGE",
						help="page to open next on the same profile and port (repeat for more)")
	parser.add_argument("--session", type=Path, help="steps a page folder's 1st run plays (clicks, text, keys), a JSON list")
	parser.add_argument("--no-isolation", action="store_true", help="serve without the 2 isolation headers (the loader's worker adds them)")
	parser.add_argument("--wasm-type", help="content type for .wasm files (application/wasm when not given)")
	parser.add_argument("--fail-once", help="answer 503 to the 1st request for a path ending with this")
	parser.add_argument("--stall", type=stall_option, metavar="SUFFIX:BYTES:SECONDS",
						help="pause the 1st answer for a path ending with SUFFIX after BYTES, for SECONDS")
	parser.add_argument("--cut", type=cut_option, metavar="SUFFIX:BYTES",
						help="end the 1st answer for a path ending with SUFFIX after BYTES, with no length")
	parser.add_argument("--encode", metavar="SUFFIX", help="send paths ending with this gzip encoded, with no length")
	parser.add_argument("--log-requests", action="store_true", help="print each GET with its status")
	parser.add_argument("--no-store", action="store_true",
						help="send a page folder's files with Cache-Control: no-store, as the editor's server does (no-cache otherwise)")
	parser.add_argument("--browser-arg", action="append", default=[], help="extra switch for the browser (repeat for more)")
	parser.add_argument("--software-adapter", action="store_true",
						help="WebGPU on SwiftShader (Chrome or Edge), for a host without a GPU")
	parser.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT,
						help=f"seconds a test (or a page with no output) may run before the browser is ended (default {DEFAULT_TIMEOUT})")
	parser.add_argument("--log", type=Path, help="combined output (default <tree>/Testing/web.log), browser profiles next to it")
	parser.add_argument("--files", type=Path, help="folder for files a page posts (default web-files next to the log)")
	args = parser.parse_args(argv)

	folder = suite_folder(args.target)
	if not (folder / args.page).is_file():
		print(f"no {folder / args.page}. Build the tree")
		return 1
	for page in args.then:
		if not (folder / page).is_file():
			print(f"no {folder / page}")
			return 1
	try:
		browser, kind = find_browser(args.browser)
	except RunError as error:
		print(error)
		return 1
	if args.software_adapter and kind != "chromium":
		print(f"--software-adapter needs Chrome or Edge (not {Path(browser[0]).name})")
		return 1
	testing = (folder.parent if folder.name == "bin" else folder) / "Testing"
	log = (args.log or testing / "web.log").resolve()
	log.parent.mkdir(parents=True, exist_ok=True)
	log.write_bytes(b"")
	pages = [args.page] + args.then + ([args.page] if args.reload else [])
	page_mode = len(pages) > 1 or not ((folder / SUITE_SCRIPT).is_file() and args.page == SUITE_PAGE)
	options = ServerOptions(not args.no_isolation, args.wasm_type, args.fail_once, args.stall, args.cut, args.encode, args.log_requests,
							"no-cache" if page_mode and not args.no_store else "no-store")
	runner = PageRunner(folder, args.page, browser, kind, log.parent / "web-profiles", args.headed, software=args.software_adapter,
						files=(args.files or log.parent / "web-files").resolve(), session=args.session.resolve() if args.session else None,
						options=options, browser_args=args.browser_arg)
	started = time.monotonic()

	if page_mode:
		if (folder / SUITE_SCRIPT).is_file():
			try:
				prepare_suite(folder)
			except RunError as error:
				print(error)
				return 1
		arguments = [part for part in args.args.split(" ") if part]
		profile = runner.new_profile() if len(pages) > 1 else None
		results = []
		for index, page in enumerate(pages):
			if profile:
				announce(log, f"[web_run] open {page}")
			runner.page = page
			code, _, killed = run_page(runner, arguments, args.timeout, log, keep_profile=profile, reloaded=index > 0)
			results.append(code if killed is None else None)
			if killed is not None:
				break
		if profile:
			shutil.rmtree(profile, ignore_errors=True)
		print(f"{args.page}: " + ", then ".join(run_suite.describe(result) for result in results) +
			  f" in {time.monotonic() - started:.0f} s")
		return 0 if all(result == 0 for result in results) else 1

	try:
		prepare_suite(folder)
	except RunError as error:
		print(error)
		return 1
	declared = list_tests(runner, args.timeout, log)
	if not declared:
		print(f"{SUITE_SCRIPT} won't list its tests" + (f" ({runner.aborted})" if getattr(runner, "aborted", None) else ""))
		for line in getattr(runner, "browser_lines", []):
			print(f"  {line}")
		return 1
	positive, _, negative = (args.filter or "").partition("-")
	patterns, excluded = run_suite.names_in(positive), run_suite.names_in(negative)
	chosen = [name for name in declared
			  if (not patterns or run_suite.matches(name, patterns)) and not run_suite.matches(name, excluded)]
	if not chosen:
		print("no tests to run")
		return 1
	print(f"{folder.parent.name}: {len(chosen)} of {len(declared)} tests in {Path(browser[0]).name}, 1 page (more after a crash or hang)",
		  flush=True)
	filters = [args.filter] if args.filter else [""]
	results, problems = run_suite.run_whole(None, None, chosen, declared, filters, args.timeout, log, True,
											launch=lambda arguments, part: runner(arguments, part, log, args.timeout, True))
	return run_suite.report(folder.parent.name, chosen, results, problems, time.monotonic() - started,
							lambda text: print(text, flush=True))


if __name__ == "__main__":
	sys.exit(main())
