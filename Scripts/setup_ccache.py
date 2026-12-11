#!/usr/bin/env python3
"""Download and configure pinned ccache for CI and SDK builds."""

import argparse
import hashlib
import os
import platform
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

CCACHE_VERSION = "4.14.4"

ASSETS = {
	"windows": {
		"name": f"ccache-{CCACHE_VERSION}-windows-x86_64.zip",
		"url": f"https://github.com/ccache/ccache/releases/download/v{CCACHE_VERSION}/ccache-{CCACHE_VERSION}-windows-x86_64.zip",
		"sha256": "e3084bd3660319dd27d561edb95e33a926b11ca1617985ea50ed8a2ec24fe80e",
		"exe": "ccache.exe",
	},
	"linux": {
		"name": f"ccache-{CCACHE_VERSION}-linux-x86_64-glibc.tar.xz",
		"url": f"https://github.com/ccache/ccache/releases/download/v{CCACHE_VERSION}/ccache-{CCACHE_VERSION}-linux-x86_64-glibc.tar.xz",
		"sha256": "dbc51b98cf6813a9c46b410d1859a010043a20e161f762e483079f87af6f34ba",
		"exe": "ccache",
	},
	"macos": {
		"name": f"ccache-{CCACHE_VERSION}-darwin.tar.gz",
		"url": f"https://github.com/ccache/ccache/releases/download/v{CCACHE_VERSION}/ccache-{CCACHE_VERSION}-darwin.tar.gz",
		"sha256": "de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72",
		"exe": "ccache",
	},
}

DEFAULT_SLOPPINESS = "pch_defines,time_macros,include_file_mtime,include_file_ctime"


def host_key():
	if os.name == "nt":
		return "windows"
	if sys.platform == "darwin":
		return "macos"
	return "linux"


def sha256_file(path):
	digest = hashlib.sha256()
	with open(path, "rb") as stream:
		for chunk in iter(lambda: stream.read(1 << 20), b""):
			digest.update(chunk)
	return digest.hexdigest()


def ensure_archive(asset, archives_dir, work_dir):
	cached = Path(archives_dir) / asset["name"] if archives_dir else None
	if cached and cached.is_file():
		if sha256_file(cached) == asset["sha256"]:
			return cached
		cached.unlink()
	destination = cached or (Path(work_dir) / asset["name"])
	destination.parent.mkdir(parents=True, exist_ok=True)
	partial = destination.with_suffix(destination.suffix + ".part")
	urllib.request.urlretrieve(asset["url"], partial)
	actual = sha256_file(partial)
	if actual != asset["sha256"]:
		partial.unlink(missing_ok=True)
		raise RuntimeError(f"SHA-256 mismatch for {asset['name']}: got {actual}, expected {asset['sha256']}")
	os.replace(partial, destination)
	return destination


def extract_binary(archive, exe_name, bin_dir):
	bin_dir = Path(bin_dir)
	bin_dir.mkdir(parents=True, exist_ok=True)
	target = bin_dir / exe_name
	archive = Path(archive)
	if archive.name.endswith(".zip"):
		with zipfile.ZipFile(archive) as zf:
			match = next((info for info in zf.infolist() if Path(info.filename).name == exe_name and not info.is_dir()), None)
			if match is None:
				raise RuntimeError(f"{exe_name} not found in {archive.name}")
			target.write_bytes(zf.read(match))
	else:
		with tarfile.open(archive) as tf:
			match = next((m for m in tf.getmembers() if m.isfile() and Path(m.name).name == exe_name), None)
			if match is None:
				raise RuntimeError(f"{exe_name} not found in {archive.name}")
			extracted = tf.extractfile(match)
			assert extracted is not None
			target.write_bytes(extracted.read())
	if os.name != "nt":
		target.chmod(target.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
	return target


def render_config(base_dir, max_size):
	# compiler_check=content avoids 0% hit rates when prebuilt clang is freshly extracted with new mtimes
	lines = [
		f"base_dir = {Path(base_dir).resolve().as_posix()}",
		"compiler_check = content",
		"compression = true",
		"compression_level = 6",
		"hash_dir = false",
		f"max_size = {max_size}",
		f"sloppiness = {DEFAULT_SLOPPINESS}",
	]
	return "\n".join(lines) + "\n"


def write_config(cache_dir, base_dir, max_size):
	cache_dir = Path(cache_dir)
	cache_dir.mkdir(parents=True, exist_ok=True)
	config = cache_dir / "ccache.conf"
	config.write_text(render_config(base_dir, max_size), encoding="utf-8", newline="\n")
	return config


def export_github_env(bin_dir, cache_dir, binary, env=os.environ):
	github_path = env.get("GITHUB_PATH")
	if github_path:
		with open(github_path, "a", encoding="utf-8", newline="\n") as out:
			out.write(f"{Path(bin_dir).resolve()}\n")
	github_env = env.get("GITHUB_ENV")
	if github_env:
		resolved_cache = str(Path(cache_dir).resolve())
		resolved_bin = str(Path(binary).resolve())
		# export an explicit script-only variable so CMake tests running with a stripped PATH never inherit a bare launcher
		with open(github_env, "a", encoding="utf-8", newline="\n") as out:
			out.write(f"CCACHE_DIR={resolved_cache}\n")
			out.write(f"SHALLTEAR_COMPILER_LAUNCHER={resolved_bin}\n")


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--cache-dir", type=Path, required=True, help="directory where ccache stores objects and ccache.conf")
	parser.add_argument("--bin-dir", type=Path, required=True, help="directory where the ccache binary is placed")
	parser.add_argument("--base-dir", type=Path, default=Path(__file__).resolve().parent.parent,
						help="repository root normalized out of compiler paths")
	parser.add_argument("--max-size", default="600M", help="ccache max_size (default 600M)")
	parser.add_argument("--archives", type=Path, help="optional archive cache directory")
	args = parser.parse_args()

	if host_key() == "linux" and platform.machine().lower() not in ("x86_64", "amd64"):
		raise RuntimeError(f"unsupported Linux architecture for pinned ccache: {platform.machine()}")
	asset = ASSETS[host_key()]
	with tempfile.TemporaryDirectory(prefix="shalltear-ccache-") as tmp:
		archive = ensure_archive(asset, args.archives, tmp)
		binary = extract_binary(archive, asset["exe"], args.bin_dir)
	write_config(args.cache_dir, args.base_dir, args.max_size)
	export_github_env(args.bin_dir, args.cache_dir, binary)

	env = dict(os.environ, CCACHE_DIR=str(args.cache_dir.resolve()))
	subprocess.run([str(binary), "--zero-stats"], env=env, check=True)
	version = subprocess.run([str(binary), "--version"], env=env, capture_output=True, text=True, check=True)
	first = version.stdout.splitlines()[0] if version.stdout else str(binary)
	print(f"ccache ready: {first} (dir={args.cache_dir.resolve()}, max_size={args.max_size})")
	return 0


if __name__ == "__main__":
	sys.exit(main())
