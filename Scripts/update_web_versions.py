#!/usr/bin/env python3
"""Writes CMake/Toolchains/WebVersions.json from Emscripten's release map + installer manifest, Node's checksums, Dawn's releases and Chrome for Testing's versions
"""

import argparse
import json
import re
import shutil
import sys
import tempfile
import urllib.request
from pathlib import Path

import fetch_prebuilt

ROOT_DIR = Path(__file__).resolve().parent.parent
VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "WebVersions.json"
TOOLS_DIR = ROOT_DIR / "External" / "Prebuilt" / "web"
NOTICES = (
	("Web-emscripten-NOTICE.txt", "Emscripten", ("LICENSE", "system/lib/libc/musl/COPYRIGHT", "system/lib/libc/musl/VERSION",
												 "system/lib/libcxx/LICENSE.TXT", "system/lib/libcxxabi/LICENSE.TXT",
												 "system/lib/libunwind/LICENSE.TXT", "system/lib/compiler-rt/LICENSE.TXT")),
	("Web-emdawnwebgpu-NOTICE.txt", "Emdawnwebgpu", ("webgpu/src/LICENSE", "webgpu/include/webgpu/webgpu.h")),
)

INSTALLER_URL = "https://raw.githubusercontent.com/emscripten-core/emsdk/main/"
RELEASE_MAP_NAME = "emscripten-releases-tags.json"
INSTALLER_MANIFEST_NAME = "emsdk_manifest.json"
EMSCRIPTEN_ARCHIVE_URL = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/{folder}/{commit}/wasm-binaries{suffix}"
NODE_URL = "https://nodejs.org/dist/v{version}/"
NODE_CHECKSUMS_NAME = "SHASUMS256.txt"
INSTALLER_PACKAGES_URL = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/deps/"
DAWN_RELEASES_URL = "https://api.github.com/repos/google/dawn/releases"
DAWN_LICENSE_URL = "https://raw.githubusercontent.com/google/dawn/{commit}/LICENSE"
CHROME_VERSIONS_URL = "https://googlechromelabs.github.io/chrome-for-testing/last-known-good-versions-with-downloads.json"

HOSTS = ("linux", "macos", "windows")
RELEASES_SDK = "releases-%releases-tag%"
EMSCRIPTEN_ARCHIVES = {"linux": ("linux", ".tar.xz"), "macos": ("mac", "-arm64.tar.xz"), "windows": ("win", ".zip")}
NODE_ARCHIVES = {
	"linux": "node-v{version}-linux-x64.tar.xz",
	"macos": "node-v{version}-darwin-arm64.tar.gz",
	"windows": "node-v{version}-win-x64.zip",
}
DAWN_ARCHIVES = {"linux": "ubuntu-latest", "macos": "macos-latest", "windows": "windows-latest"}
CHROME_PLATFORMS = {"linux": "linux64", "macos": "mac-arm64", "windows": "win64"}
FLOOR = {"read": "2026-11-28", "chrome": 137, "firefox": 153, "safari": 27}


def select_emscripten(release_map, wanted=None):
	version = wanted or release_map["aliases"]["latest"]
	commit = release_map["releases"].get(version)
	if not commit:
		raise RuntimeError(f"Emscripten {version} isn't in the release map")
	return version, commit


def paired_version(manifest, tool):
	for sdk in manifest["sdks"]:
		if sdk["version"] != RELEASES_SDK or sdk.get("bitness") != 64:
			continue
		for dependency in sdk["deps"]:
			match = re.fullmatch(rf"{tool}-([\d.]+)-64bit", dependency)
			if match:
				return match.group(1)
	raise RuntimeError(f"Emscripten's installer manifest pairs no {tool} with its releases")


def installer_archive(manifest, tool, version, host_key, arch="x86_64"):
	for entry in manifest["tools"]:
		if entry["id"] == tool and entry["version"] == version and entry.get("arch") == arch and host_key in entry:
			return entry[host_key]
	raise RuntimeError(f"Emscripten's installer manifest has no {host_key} of {tool} {version}")


def parse_checksums(text):
	checksums = {}
	for line in text.splitlines():
		parts = line.split()
		if len(parts) == 2:
			checksums[parts[1]] = parts[0]
	return checksums


def select_dawn(releases, wanted=None):
	for release in releases:
		if wanted:
			if release["tag_name"] == wanted:
				return release
		elif not release.get("draft") and not release.get("prerelease"):
			return release
	raise RuntimeError(f"Dawn release {wanted} was not found" if wanted else "Dawn has no release")


def select_dawn_asset(release, pattern):
	for asset in release["assets"]:
		match = re.fullmatch(pattern, asset["name"])
		if not match:
			continue
		digest = asset.get("digest") or ""
		if not digest.startswith("sha256:"):
			raise RuntimeError(f"Dawn {release['tag_name']} lists no SHA-256 for {asset['name']}")
		return asset, match
	raise RuntimeError(f"Dawn {release['tag_name']} has no asset named like '{pattern}'")


def select_chrome(versions):
	stable = versions["channels"]["Stable"]
	urls = {}
	for host, platform in CHROME_PLATFORMS.items():
		found = [download["url"] for download in stable["downloads"]["chrome"] if download["platform"] == platform]
		if not found:
			raise RuntimeError(f"Chrome for Testing {stable['version']} has no archive for {platform}")
		urls[host] = found[0]
	return stable["version"], urls


def archive_entry(url, key, hash_archive, size=None, sha256=None):
	digest, size = hash_archive(url, fetch_prebuilt.keyed_archive_name(url, key), size, sha256)
	return {"url": url, "size": size, "sha256": digest}


def dawn_entry(asset, key, hash_archive):
	return archive_entry(asset["browser_download_url"], key, hash_archive, asset["size"], asset["digest"].removeprefix("sha256:"))


# bytes extracted by fetch_prebuilt per tool/host (editor's size on disk)
def add_kept(versions, measure):
	license = versions["dawn"]["license"]["size"]
	for host in HOSTS:
		for component in fetch_prebuilt.web_components(versions, host):
			if "kept" in component.entry:
				continue
			kept = measure(component.entry["url"], component.key, component.top, component.kept)
			component.entry["kept"] = kept + (license if component.folder == "tint" else 0)


# hash_archive(url, name, size, sha256) -> (sha256, size) of verified download
def build_versions(release_map, manifest, read_node_checksums, dawn_releases, chrome_versions, hash_archive, options=None, measure=None, previous=None):
	options = options or {}
	emscripten, emscripten_commit = select_emscripten(release_map, options.get("emscripten"))
	node = paired_version(manifest, "node")
	python = paired_version(manifest, "python")
	python_urls = {
		"macos": INSTALLER_PACKAGES_URL + installer_archive(manifest, "python", python, "url_macos", arch="arm64"),
		"windows": INSTALLER_PACKAGES_URL + installer_archive(manifest, "python", python, "url_windows", arch="x86_64"),
	}
	checksums = parse_checksums(read_node_checksums(node))
	node_names = {host: NODE_ARCHIVES[host].format(version=node) for host in HOSTS}
	for name in node_names.values():
		if name not in checksums:
			raise RuntimeError(f"Node {node} lists no SHA-256 for {name}")

	release = select_dawn(dawn_releases, options.get("dawn"))
	tag = release["tag_name"]
	dawn_archives = {host: select_dawn_asset(release, rf"Dawn-([0-9a-f]{{40}})-{DAWN_ARCHIVES[host]}-Release\.tar\.gz") for host in HOSTS}
	bindings, _ = select_dawn_asset(release, rf"emdawnwebgpu_pkg-{re.escape(tag)}\.zip")
	dawn_commits = sorted({match.group(1) for _, match in dawn_archives.values()})
	if len(dawn_commits) != 1:
		raise RuntimeError(f"Dawn {tag} has archives of {len(dawn_commits)} commits")
	dawn_commit = dawn_commits[0]
	chrome, chrome_urls = select_chrome(chrome_versions)

	emscripten_hosts = {}
	for host in HOSTS:
		folder, suffix = EMSCRIPTEN_ARCHIVES[host]
		url = EMSCRIPTEN_ARCHIVE_URL.format(folder=folder, commit=emscripten_commit, suffix=suffix)
		emscripten_hosts[host] = archive_entry(url, emscripten, hash_archive)
	node_url = NODE_URL.format(version=node)
	dawn_hosts = {}
	prev_dawn = (previous or {}).get("dawn") or {}
	prev_macos_tint = (prev_dawn.get("hosts") or {}).get("macos") if prev_dawn.get("commit") == dawn_commit else None
	for host, (asset, _) in dawn_archives.items():
		if host == "macos" and prev_macos_tint and not prev_macos_tint.get("url", "").startswith("https://github.com/google/dawn/"):
			dawn_hosts[host] = dict(prev_macos_tint)
		else:
			dawn_hosts[host] = dawn_entry(asset, dawn_commit, hash_archive)
	versions = {
		"floor": dict(FLOOR),
		"emscripten": {"version": emscripten, "commit": emscripten_commit, "hosts": emscripten_hosts},
		"node": {
			"version": node,
			"hosts": {host: archive_entry(node_url + name, node, hash_archive, sha256=checksums[name]) for host, name in node_names.items()},
		},
		"python": {"version": python, "hosts": {host: archive_entry(url, python, hash_archive) for host, url in python_urls.items()}},
		"dawn": {
			"tag": tag,
			"commit": dawn_commit,
			"hosts": dawn_hosts,
			"bindings": dawn_entry(bindings, tag, hash_archive),
			"license": archive_entry(DAWN_LICENSE_URL.format(commit=dawn_commit), "dawn-" + dawn_commit, hash_archive),
		},
		"test": {"chrome": {"version": chrome, "hosts": {host: archive_entry(chrome_urls[host], chrome, hash_archive) for host in HOSTS}}},
	}
	if measure:
		add_kept(versions, measure)
	return versions


def download(url, dest):
	print(f"  downloading {url}")
	request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 (Shalltear update_web_versions)"})
	with urllib.request.urlopen(request) as response, open(dest, "wb") as out:
		shutil.copyfileobj(response, out)


def make_archive_hasher(folder):
	def hash_archive(url, name, size, sha256):
		path = Path(folder) / name
		if not path.is_file() or (size and path.stat().st_size != size):
			download(url, path)
		found = path.stat().st_size
		if size and found != size:
			raise RuntimeError(f"{url} is {found} bytes ({size} expected)")
		digest = fetch_prebuilt.file_digest(path, "sha256")
		if sha256 and digest != sha256:
			raise RuntimeError(f"SHA-256 mismatch for {url}\n  published {sha256}\n  got       {digest}")
		return digest, found

	return hash_archive


def make_archive_measurer(folder):
	def measure(url, key, top, kept):
		return fetch_prebuilt.kept_bytes(Path(folder) / fetch_prebuilt.keyed_archive_name(url, key), top, kept)

	return measure


def fetch_text(url):
	print(f"  downloading {url}")
	request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 (Shalltear update_web_versions)"})
	with urllib.request.urlopen(request) as response:
		return response.read().decode("utf-8")


def write_versions(path, versions):
	Path(path).parent.mkdir(parents=True, exist_ok=True)
	with open(path, "w", encoding="utf-8", newline="\n") as out:
		out.write(json.dumps(versions, indent="\t") + "\n")


def leading_comment(text):
	lines = []
	for line in text.split("\n"):
		if not line.startswith("//"):
			break
		lines.append(line[3:] if line.startswith("// ") else line[2:])
	return "\n".join(lines)


def notice_text(label, version, folder, files):
	parts = [f"{label} {version}"]
	for relative in files:
		path = Path(folder) / relative
		if not path.is_file():
			raise RuntimeError(f"{path} was not found. Run python Scripts/fetch_prebuilt.py --toolchain --web")
		text = path.read_bytes().decode("utf-8").replace("\r\n", "\n")
		parts.append(f"==== {relative} ====\n\n{(leading_comment(text) if relative.endswith('.h') else text).strip()}")
	return "\n\n".join(parts) + "\n"


def write_notices(versions, tools=TOOLS_DIR, out=VERSIONS_PATH.parent):
	folders = {"Emscripten": (versions["emscripten"]["version"], Path(tools) / "emscripten" / versions["emscripten"]["version"] / "emscripten"),
			   "Emdawnwebgpu": (versions["dawn"]["tag"], Path(tools) / "emdawnwebgpu" / versions["dawn"]["tag"])}
	written = []
	for name, label, files in NOTICES:
		version, folder = folders[label]
		path = Path(out) / name
		path.write_bytes(notice_text(label, version, folder, files).encode("utf-8"))
		written.append(path)
	return written


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--emscripten", help="Emscripten version (newest release if omitted)")
	parser.add_argument("--dawn", help="Dawn release tag (newest release if omitted)")
	parser.add_argument("--archives", type=Path, help="keep downloaded archives in this directory and reuse them")
	parser.add_argument("--notices", action="store_true",
						help="write the Web tools' notices files from the fetched tools at WebVersions.json's versions (no download)")
	args = parser.parse_args()

	if args.notices:
		try:
			written = write_notices(json.loads(VERSIONS_PATH.read_bytes()))
		except (RuntimeError, OSError) as error:
			print(f"Error: {error}")
			return 1
		for path in written:
			print(f"{path} ({path.stat().st_size:,} B)")
		print("  Next: python Scripts/generate_notices.py")
		return 0

	try:
		release_map = json.loads(fetch_text(INSTALLER_URL + RELEASE_MAP_NAME))
		manifest = json.loads(fetch_text(INSTALLER_URL + INSTALLER_MANIFEST_NAME))
		if args.dawn:
			dawn_releases = [json.loads(fetch_text(f"{DAWN_RELEASES_URL}/tags/{args.dawn}"))]
		else:
			dawn_releases = json.loads(fetch_text(DAWN_RELEASES_URL + "?per_page=5"))
		chrome_versions = json.loads(fetch_text(CHROME_VERSIONS_URL))
		options = {"emscripten": args.emscripten, "dawn": args.dawn}
		previous = json.loads(VERSIONS_PATH.read_text(encoding="utf-8")) if VERSIONS_PATH.is_file() else None
		with tempfile.TemporaryDirectory() as tmp:
			folder = args.archives.resolve() if args.archives else Path(tmp)
			folder.mkdir(parents=True, exist_ok=True)
			versions = build_versions(release_map, manifest, lambda version: fetch_text(NODE_URL.format(version=version) + NODE_CHECKSUMS_NAME),
							dawn_releases, chrome_versions, make_archive_hasher(folder), options, make_archive_measurer(folder), previous=previous)
	except (RuntimeError, OSError) as error:
		print(f"Error: {error}")
		return 1

	write_versions(VERSIONS_PATH, versions)
	print(f"{VERSIONS_PATH} -> Emscripten {versions['emscripten']['version']}, Node {versions['node']['version']}, "
		  f"Python {versions['python']['version']}, Dawn {versions['dawn']['tag']}, Chrome for Testing {versions['test']['chrome']['version']}")
	print("  Next: python Scripts/fetch_prebuilt.py --toolchain --web --web-test -> python Scripts/update_web_versions.py --notices")
	return 0


if __name__ == "__main__":
	sys.exit(main())
