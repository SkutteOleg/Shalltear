#!/usr/bin/env python3
"""Build, bundle, and run ShalltearTests in an iOS Simulator via xcrun simctl.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_BUILD = "build-iossimulator-arm64-static"
DEFAULT_PRESET = "iossimulator-arm64-static-debug"
BUNDLE_ID = "dev.shalltear.tests"
TEST_BINARY = "ShalltearTests"
SHADER_FILE = "ShalltearTestShaders.slprebuilt"
COOK_SHADERS_FLAG = "--shalltear-cook-test-shaders"
EXIT_PREFIX = "SHALLTEAR_IOS_EXIT="
DEFAULT_TIMEOUT = 600
COOK_TIMEOUT = 600
ANNOTATION_LIMIT = 15

GTEST_RUN = re.compile(r"^\[ RUN      \] (\S+)")
GTEST_END = re.compile(r"^\[ +(OK|FAILED|SKIPPED) +\] ([^ ,]+)")
GTEST_LOC = re.compile(r"^(.+?):(\d+): ")

HOST_TREES = (
	"build-macos-static-release",
	"build-macos-static",
	"build-macos-release",
	"build-macos",
)
SHADER_INPUT_DIRS = (
	"EngineAssets/Shaders",
	"Source/Tests/Fixtures/Graphics",
)
STAGE_FILES = (
	"LICENSE.txt",
	"CMakePresets.json",
	"CMakeLists.txt",
	"THIRD-PARTY-NOTICES.txt",
	"THIRD-PARTY-NOTICES-Runtime.txt",
)
STAGE_DIRS = (
	"EngineAssets",
	"Source/Tests/Fixtures",
)


class RunError(Exception):
	pass


def find_host_test_binary(checkout=ROOT_DIR, trees=HOST_TREES):
	checkout = Path(checkout)
	for name in trees:
		candidate = checkout / name / "bin" / TEST_BINARY
		if candidate.is_file():
			return candidate
	return None


def shader_inputs_digest(checkout=ROOT_DIR, extra_dirs=SHADER_INPUT_DIRS):
	checkout = Path(checkout)
	digest = hashlib.sha256()
	digest.update(b"msl-v1\n")
	for rel in extra_dirs:
		root = checkout / rel
		if not root.exists():
			continue
		for path in sorted(p for p in root.rglob("*") if p.is_file()):
			st = path.stat()
			digest.update(f"{path.relative_to(checkout).as_posix()}|{st.st_size}|{st.st_mtime_ns}\n".encode("utf-8"))
	return digest.hexdigest()


def cook_msl_shaders(output_path, checkout=ROOT_DIR, host_binary=None, say=print):
	output_path = Path(output_path)
	stamp_path = output_path.with_suffix(output_path.suffix + ".digest")
	digest = shader_inputs_digest(checkout)
	if output_path.is_file() and stamp_path.is_file() and stamp_path.read_text(encoding="utf-8").strip() == digest:
		return False
	binary = Path(host_binary) if host_binary else find_host_test_binary(checkout)
	if not binary or not binary.is_file():
		raise RunError(
			"host macOS ShalltearTests binary not found for cooking MSL test shaders. "
			"Build macos-debug or macos-static-debug first."
		)
	output_path.parent.mkdir(parents=True, exist_ok=True)
	stamp_path.unlink(missing_ok=True)
	started = time.monotonic()
	result = subprocess.run(
		[str(binary), COOK_SHADERS_FLAG, str(output_path), "msl"],
		cwd=str(checkout),
		capture_output=True,
		text=True,
		errors="replace",
		timeout=COOK_TIMEOUT,
	)
	if result.returncode != 0 or not output_path.is_file():
		combined = (result.stdout + "\n" + result.stderr).strip()
		raise RunError(f"MSL test shaders failed to cook (rc={result.returncode}):\n{combined}")
	stamp_path.write_text(digest + "\n", encoding="utf-8")
	say(f"cooked MSL test shaders: {output_path.stat().st_size / 1e6:.2f} MB in {time.monotonic() - started:.1f}s")
	return True


def build_info_plist(bundle_id=BUNDLE_ID, executable_name=TEST_BINARY, min_os="17.0"):
	return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleDisplayName</key>
	<string>{executable_name}</string>
	<key>CFBundleExecutable</key>
	<string>{executable_name}</string>
	<key>CFBundleIdentifier</key>
	<string>{bundle_id}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>{executable_name}</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleShortVersionString</key>
	<string>1.0</string>
	<key>CFBundleVersion</key>
	<string>1</string>
	<key>LSRequiresIPhoneOS</key>
	<true/>
	<key>MinimumOSVersion</key>
	<string>{min_os}</string>
	<key>UIDeviceFamily</key>
	<array>
		<integer>1</integer>
		<integer>2</integer>
	</array>
	<key>UISupportedInterfaceOrientations</key>
	<array>
		<string>UIInterfaceOrientationPortrait</string>
		<string>UIInterfaceOrientationLandscapeLeft</string>
		<string>UIInterfaceOrientationLandscapeRight</string>
	</array>
	<key>NSAppTransportSecurity</key>
	<dict>
		<key>NSAllowsLocalNetworking</key>
		<true/>
		<key>NSAllowsArbitraryLoads</key>
		<true/>
	</dict>
</dict>
</plist>
"""


def _copy_tree(src, dst):
	if dst.exists():
		shutil.rmtree(dst)
	shutil.copytree(src, dst)


def assemble_app_bundle(binary_path, app_dir, shader_file=None, checkout=ROOT_DIR, bundle_id=BUNDLE_ID):
	binary_path = Path(binary_path)
	app_dir = Path(app_dir)
	checkout = Path(checkout)
	if not binary_path.is_file():
		raise RunError(f"test binary not found: {binary_path}")

	if app_dir.exists():
		shutil.rmtree(app_dir)
	app_dir.mkdir(parents=True, exist_ok=True)

	exe_name = binary_path.name
	dst_binary = app_dir / exe_name
	shutil.copy2(binary_path, dst_binary)
	dst_binary.chmod(0o755)

	(app_dir / "Info.plist").write_text(
		build_info_plist(bundle_id=bundle_id, executable_name=exe_name),
		encoding="utf-8",
	)

	if shader_file and Path(shader_file).is_file():
		shutil.copy2(shader_file, app_dir / SHADER_FILE)

	for rel in STAGE_FILES:
		src = checkout / rel
		if src.is_file():
			shutil.copy2(src, app_dir / rel)

	for rel in STAGE_DIRS:
		src = checkout / rel
		if src.is_dir():
			_copy_tree(src, app_dir / rel)

	packages_dir = binary_path.parent / "Packages"
	if packages_dir.is_dir():
		_copy_tree(packages_dir, app_dir / "Packages")

	return app_dir


def sign_app_bundle(app_dir, identity="-"):
	result = subprocess.run(
		["codesign", "--force", "--sign", identity, str(app_dir)],
		capture_output=True,
		text=True,
		errors="replace",
	)
	if result.returncode != 0:
		raise RunError(f"codesign failed ({result.returncode}):\n{(result.stdout + result.stderr).strip()}")


def _runtime_version_key(runtime_id):
	match = re.search(r"iOS-(\d+)-(\d+)(?:-(\d+))?", runtime_id)
	if not match:
		return (0, 0, 0)
	return (int(match.group(1)), int(match.group(2)), int(match.group(3) or 0))


def pick_simulator(devices_data, requested=None):
	ios_candidates = []
	for runtime_id, devices in devices_data.get("devices", {}).items():
		if "iOS" not in runtime_id:
			continue
		ver = _runtime_version_key(runtime_id)
		for dev in devices:
			if not dev.get("isAvailable", True):
				continue
			ios_candidates.append((ver, runtime_id, dev))

	if not ios_candidates:
		raise RunError("no available iOS Simulator found. Install an iOS Simulator runtime in Xcode.")

	if requested:
		for _, _, dev in ios_candidates:
			if dev.get("udid") == requested or dev.get("name") == requested:
				return dev
		raise RunError(f"requested iOS Simulator '{requested}' not found")

	# prefer an already-booted iPhone Simulator, otherwise newest iOS runtime iPhone
	ios_candidates.sort(
		key=lambda item: (
			1 if item[2].get("state") == "Booted" else 0,
			item[0],
			1 if "iPhone" in item[2].get("name", "") else 0,
		),
		reverse=True,
	)
	return ios_candidates[0][2]


def list_simulators():
	result = subprocess.run(
		["xcrun", "simctl", "list", "devices", "available", "--json"],
		capture_output=True,
		text=True,
		errors="replace",
	)
	if result.returncode != 0:
		raise RunError(f"xcrun simctl list failed ({result.returncode}):\n{result.stderr.strip()}")
	return json.loads(result.stdout)


def parse_exit_code(output, process_returncode=0):
	code = None
	for line in output.splitlines():
		idx = line.find(EXIT_PREFIX)
		if idx >= 0:
			raw = line[idx + len(EXIT_PREFIX):].strip().split()[0]
			try:
				code = int(raw)
			except ValueError:
				pass
	if code is not None:
		if code == 0 and process_returncode != 0:
			return process_returncode
		return code
	if process_returncode != 0:
		return process_returncode
	if "[  FAILED  ]" in output:
		return 1
	if "[  PASSED  ]" in output:
		return 0
	return None


def _gh_escape(text, property_value=False):
	escaped = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
	if property_value:
		escaped = escaped.replace(":", "%3A").replace(",", "%2C")
	return escaped


def parse_gtest_failures(output):
	failed = []
	current = None
	lines = []
	for raw in output.splitlines():
		line = raw.rstrip("\r")
		match = GTEST_RUN.match(line)
		if match:
			current, lines = match.group(1), []
			continue
		match = GTEST_END.match(line)
		if match and match.group(2) == current:
			if match.group(1) == "FAILED":
				failed.append((current, list(lines)))
			current, lines = None, []
			continue
		if current is not None:
			lines.append(line)
	return failed, current


def summarize_crash_report(binary_name, started_epoch, reports_dir=None):
	root = Path(reports_dir) if reports_dir is not None else (Path.home() / "Library" / "Logs" / "DiagnosticReports")
	if not root.is_dir():
		return ""
	candidates = []
	for path in root.glob(f"{binary_name}*.ips"):
		try:
			mtime = path.stat().st_mtime
		except OSError:
			continue
		if started_epoch is None or mtime >= started_epoch - 2.0:
			candidates.append((mtime, path))
	if not candidates:
		return ""
	candidates.sort(key=lambda item: item[0], reverse=True)
	report_path = candidates[0][1]
	try:
		text = report_path.read_text(encoding="utf-8", errors="replace")
	except OSError:
		return ""
	# .ips reports have a 1-line JSON header followed by the JSON payload
	nl = text.find("\n")
	if nl < 0:
		return ""
	try:
		payload = json.loads(text[nl + 1:])
	except json.JSONDecodeError:
		return f"crash report: {report_path.name}"
	parts = [f"crash report: {report_path.name}"]
	exc = payload.get("exception") or {}
	if exc:
		parts.append(
			f"exception: {exc.get('type', '')} {exc.get('signal', '')} {exc.get('subtype', '')}".strip()
		)
	term = payload.get("termination") or {}
	if term:
		reasons = term.get("reasons") or []
		reason_text = "; ".join(str(r) for r in reasons[:2])
		parts.append(
			f"termination: {term.get('namespace', '')} code={term.get('code', '')} {term.get('indicator', '')} {reason_text}".strip()
		)
	asi = payload.get("asi") or {}
	if isinstance(asi, dict) and asi:
		for key, vals in list(asi.items())[:2]:
			if isinstance(vals, list) and vals:
				parts.append(f"asi[{key}]: {vals[0]}")
	threads = payload.get("threads") or []
	fault_idx = payload.get("faultingThread")
	images = payload.get("usedImages") or []
	if isinstance(fault_idx, int) and 0 <= fault_idx < len(threads):
		frames = threads[fault_idx].get("frames") or []
		frame_names = []
		for frame in frames[:6]:
			img_idx = frame.get("imageIndex")
			img_name = images[img_idx].get("name", "?") if isinstance(img_idx, int) and 0 <= img_idx < len(images) else "?"
			sym = frame.get("symbol") or f"+{frame.get('imageOffset', 0)}"
			frame_names.append(f"{img_name}:{sym}")
		if frame_names:
			parts.append("frames: " + " <- ".join(frame_names))
	return "\n".join(parts)


def emit_github_annotations(
	output,
	returncode,
	binary_name=TEST_BINARY,
	started_epoch=None,
	extra_error="",
	environment=os.environ,
	say=print,
	reports_dir=None,
):
	failed, in_progress = parse_gtest_failures(output)
	crash = ""
	if not failed and (returncode != 0 or extra_error):
		crash = summarize_crash_report(binary_name, started_epoch, reports_dir=reports_dir)
		if crash:
			say(crash)
	if environment.get("GITHUB_ACTIONS") != "true":
		return
	workspace = environment.get("GITHUB_WORKSPACE")
	if failed:
		for name, lines in failed[:ANNOTATION_LIMIT]:
			file_prop = ""
			line_prop = ""
			for line in lines:
				match = GTEST_LOC.match(line)
				if match:
					path_text = match.group(1).replace("\\", "/")
					if workspace:
						ws_prefix = workspace.replace("\\", "/").rstrip("/") + "/"
						if path_text.startswith(ws_prefix):
							path_text = path_text[len(ws_prefix):]
					file_prop = f"file={_gh_escape(path_text, True)},"
					line_prop = f"line={match.group(2)},"
					break
			body = "\n".join(lines[:6]) if lines else "failed"
			say(f"::error {file_prop}{line_prop}title={_gh_escape(name, True)}::{_gh_escape(body)}")
		return
	details = []
	if extra_error:
		details.append(extra_error)
	elif returncode is not None:
		details.append(f"exit={returncode}")
	if in_progress:
		details.append(f"in_progress={in_progress}")
	if crash:
		details.append(crash)
	non_empty = [line.rstrip("\r") for line in output.splitlines() if line.strip()]
	if non_empty:
		details.append("tail:\n" + "\n".join(non_empty[-12:]))
	say(f"::error title=iOS Simulator::{_gh_escape(chr(10).join(details))}")


def boot_simulator(udid, say=print):
	subprocess.run(["xcrun", "simctl", "boot", udid], capture_output=True, text=True)
	status = subprocess.run(
		["xcrun", "simctl", "bootstatus", udid, "-b"],
		capture_output=True,
		text=True,
		timeout=180,
	)
	if status.returncode != 0:
		raise RunError(f"simulator {udid} failed to boot:\n{(status.stdout + status.stderr).strip()}")
	say(f"simulator ready: {udid}")


def run_in_simulator(app_dir, gtest_args, bundle_id=BUNDLE_ID, simulator=None, timeout=DEFAULT_TIMEOUT, say=print):
	dev = pick_simulator(list_simulators(), requested=simulator)
	udid = dev["udid"]
	say(f"using iOS Simulator: {dev['name']} ({udid}, state={dev.get('state')})")
	if dev.get("state") != "Booted":
		boot_simulator(udid, say=say)

	subprocess.run(["xcrun", "simctl", "terminate", udid, bundle_id], capture_output=True, text=True)

	install = subprocess.run(
		["xcrun", "simctl", "install", udid, str(app_dir)],
		capture_output=True,
		text=True,
		errors="replace",
		timeout=120,
	)
	if install.returncode != 0:
		raise RunError(f"simctl install failed ({install.returncode}):\n{(install.stdout + install.stderr).strip()}")

	cmd = ["xcrun", "simctl", "launch", "--console-pty", udid, bundle_id] + list(gtest_args)
	started_epoch = time.time()
	binary_name = Path(app_dir).stem
	try:
		proc = subprocess.run(
			cmd,
			capture_output=True,
			text=True,
			errors="replace",
			timeout=timeout,
		)
	except subprocess.TimeoutExpired as exc:
		subprocess.run(["xcrun", "simctl", "terminate", udid, bundle_id], capture_output=True, text=True)
		partial = (exc.stdout or "") + (exc.stderr or "")
		if isinstance(partial, bytes):
			partial = partial.decode("utf-8", errors="replace")
		if partial:
			sys.stdout.write(partial)
		reason = f"iOS Simulator run timed out after {timeout}s"
		emit_github_annotations(partial, -1, binary_name=binary_name, started_epoch=started_epoch, extra_error=reason, say=say)
		raise RunError(reason)

	combined = proc.stdout + proc.stderr
	sys.stdout.write(combined)
	sys.stdout.flush()

	parsed = parse_exit_code(combined, process_returncode=proc.returncode)
	if parsed is not None:
		if parsed != 0:
			emit_github_annotations(combined, parsed, binary_name=binary_name, started_epoch=started_epoch, say=say)
		return parsed
	reason = "test run ended without reporting exit status"
	emit_github_annotations(combined, proc.returncode, binary_name=binary_name, started_epoch=started_epoch, extra_error=reason, say=say)
	raise RunError(reason)


def build_simulator_tests(build_dir, checkout=ROOT_DIR, say=print):
	checkout = Path(checkout)
	build_dir = Path(build_dir)
	env = os.environ.copy()
	prebuilt_bins = [
		str(checkout / "External" / "Prebuilt" / "cmake" / "bin"),
		str(checkout / "External" / "Prebuilt" / "ninja"),
	]
	env["PATH"] = os.pathsep.join(prebuilt_bins + [env.get("PATH", "")])
	cmake = shutil.which("cmake", path=env["PATH"]) or "cmake"
	if not (build_dir / "CMakeCache.txt").is_file():
		say(f"configuring {DEFAULT_PRESET}...")
		cfg = subprocess.run([cmake, "--preset", DEFAULT_PRESET], cwd=str(checkout), env=env)
		if cfg.returncode != 0:
			raise RunError(f"cmake configure failed ({cfg.returncode})")
	say(f"building {TEST_BINARY} in {build_dir}...")
	bld = subprocess.run([cmake, "--build", str(build_dir), "--target", TEST_BINARY, "--parallel"], cwd=str(checkout), env=env)
	if bld.returncode != 0:
		raise RunError(f"cmake build failed ({bld.returncode})")


def main(argv=None):
	ap = argparse.ArgumentParser(description="Build and run ShalltearTests in iOS Simulator")
	ap.add_argument("--build", default=DEFAULT_BUILD, help="iOS Simulator build directory")
	ap.add_argument("--filter", default="", help="GoogleTest --gtest_filter pattern")
	ap.add_argument("--simulator", default="", help="Simulator UDID or exact name")
	ap.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT, help="Execution timeout in seconds")
	ap.add_argument("--no-build", action="store_true", help="Skip cmake build step")
	ap.add_argument("--no-cook-shaders", action="store_true", help="Skip cooking MSL prebuilt test shaders")
	ap.add_argument("--host-binary", default="", help="Explicit host macOS ShalltearTests binary for cooking MSL shaders")
	ap.add_argument("--bundle-only", default="", help="Assemble and sign the .app at this path, then exit without launching")
	ap.add_argument("extra", nargs=argparse.REMAINDER, help="Extra arguments passed to ShalltearTests (prefix with --)")
	args = ap.parse_args(argv)

	build_dir = Path(args.build)
	if not build_dir.is_absolute():
		build_dir = ROOT_DIR / build_dir

	try:
		if not args.no_build:
			build_simulator_tests(build_dir)

		binary = build_dir / "bin" / TEST_BINARY
		shader_file = build_dir / "bin" / SHADER_FILE
		if not args.no_cook_shaders:
			cook_msl_shaders(shader_file, host_binary=args.host_binary or None)

		app_dir = Path(args.bundle_only) if args.bundle_only else (build_dir / "bin" / f"{TEST_BINARY}.app")
		assemble_app_bundle(binary, app_dir, shader_file=shader_file if shader_file.is_file() else None)
		sign_app_bundle(app_dir)

		if args.bundle_only:
			print(f"staged signed app bundle: {app_dir}")
			return 0

		gtest_args = list(args.extra[1:]) if args.extra and args.extra[0] == "--" else list(args.extra)
		if args.filter:
			gtest_args.insert(0, f"--gtest_filter={args.filter}")

		return run_in_simulator(
			app_dir,
			gtest_args,
			simulator=args.simulator or None,
			timeout=args.timeout,
		)
	except RunError as err:
		sys.stderr.write(f"error: {err}\n")
		if os.environ.get("GITHUB_ACTIONS") == "true" and not str(err).startswith(("iOS Simulator run timed out", "test run ended without")):
			print(f"::error title=iOS Simulator::{_gh_escape(str(err))}", flush=True)
		return 1


if __name__ == "__main__":
	sys.exit(main())
