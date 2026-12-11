import contextlib
import copy
import hashlib
import io
import json
import shutil
import tempfile
import unittest
from pathlib import Path

import update_web_versions

BUILDS = "https://storage.googleapis.com/webassembly/emscripten-releases-builds/"
NODE = "https://nodejs.org/dist/v24.19.0/"
DAWN = "https://github.com/google/dawn/releases/download/"
CHROME = "https://storage.googleapis.com/chrome-for-testing-public/158.0.8127.107/"
NEW_COMMIT = "e7dd86c48cc66556df5a09290e7f3d9e9ace9d8b"
OLD_COMMIT = "2ec3ed59233cc649f6efafeda966d2215ed59e2c"

RELEASE_MAP = {
	"aliases": {"latest": "7.0.1", "latest-sdk": "latest"},
	"releases": {
		"7.0.1": "9146b21a8350e85c9934cf570f7a6ceb7470623b",
		"7.0.1-asserts": "9d8afc53ec486e16f10c3c33de1f49bf9d658ab2",
		"7.0.0": "6afbd83493d647051772d491124187d4e9a0cda9",
	},
}

MANIFEST = {
	"tools": [
		{"id": "node", "version": "22.16.0", "bitness": 64, "arch": "x86_64", "url_windows": "node-v22.16.0-win-x64.zip"},
		{"id": "node", "version": "24.19.0", "bitness": 64, "arch": "x86_64", "url_windows": "node-v24.19.0-win-x64.zip"},
		{"id": "python", "version": "3.13.3", "bitness": 64, "arch": "x86_64", "url_windows": "python-3.13.3-0-win-amd64.zip"},
		{"id": "python", "version": "3.13.3", "bitness": 64, "arch": "arm64", "url_macos": "python-3.13.3-0-macos-arm64.tar.gz"},
	],
	"sdks": [
		{"version": "main", "bitness": 64, "deps": ["python-3.9.2-64bit", "llvm-git-main-64bit", "node-22.16.0-64bit"]},
		{"version": "main", "bitness": 32, "deps": ["llvm-git-main-32bit"], "os": "linux"},
		{"version": "releases-%releases-tag%", "bitness": 64,
		 "deps": ["node-24.19.0-64bit", "python-3.13.3-64bit", "releases-%releases-tag%-64bit"],
		 "deps_linux": ["node-24.19.0-64bit", "releases-%releases-tag%-64bit"]},
	],
}


def published(url):
	return hashlib.sha256(url.encode()).hexdigest()


NODE_CHECKSUMS = "\n".join(f"{published(NODE + name)}  {name}" for name in (
	"node-v24.19.0-darwin-arm64.tar.gz", "node-v24.19.0-headers.tar.gz", "node-v24.19.0-linux-x64.tar.xz",
	"node-v24.19.0-win-arm64.zip", "node-v24.19.0-win-x64.zip")) + "\n"


def dawn_asset(tag, name, size, digest=True):
	url = f"{DAWN}{tag}/{name}"
	asset = {"name": name, "size": size, "browser_download_url": url}
	if digest:
		asset["digest"] = "sha256:" + published(url)
	return asset


def dawn_release(tag, commit, draft=False):
	return {"tag_name": tag, "draft": draft, "prerelease": False, "assets": [
		dawn_asset(tag, f"dawn-android-{commit}.tar.gz", 48),
		dawn_asset(tag, f"Dawn-{commit}-macos-latest-Debug.tar.gz", 500),
		dawn_asset(tag, f"Dawn-{commit}-macos-latest-Release.tar.gz", 12),
		dawn_asset(tag, f"Dawn-{commit}-ubuntu-latest-Debug.tar.gz", 650),
		dawn_asset(tag, f"Dawn-{commit}-ubuntu-latest-Release.tar.gz", 25),
		dawn_asset(tag, f"Dawn-{commit}-windows-latest-Debug.tar.gz", 299),
		dawn_asset(tag, f"Dawn-{commit}-windows-latest-Release.tar.gz", 109),
		dawn_asset(tag, f"emdawnwebgpu-{tag}.remoteport.py", 7),
		dawn_asset(tag, f"emdawnwebgpu_pkg-{tag}.zip", 134),
	]}


DAWN_RELEASES = [
	dawn_release("v20261204.010203", "0" * 40, draft=True),
	dawn_release("v20261203.214319", NEW_COMMIT),
	dawn_release("v20261202.174758", OLD_COMMIT),
]

CHROME_VERSIONS = {"channels": {
	"Stable": {"channel": "Stable", "version": "158.0.8127.107", "downloads": {
		"chrome": [{"platform": platform, "url": f"{CHROME}{platform}/chrome-{platform}.zip"} for platform in ("linux64", "mac-arm64", "win32", "win64")],
		"chromedriver": [{"platform": "win64", "url": f"{CHROME}win64/chromedriver-win64.zip"}],
	}},
	"Beta": {"channel": "Beta", "version": "159.0.8200.10", "downloads": {"chrome": []}},
}}


class Hasher:

	def __init__(self):
		self.calls = []

	def __call__(self, url, name, size, sha256):
		self.calls.append((url, name, size, sha256))
		return sha256 or published(url), size if size is not None else 179


def build(release_map=RELEASE_MAP, manifest=MANIFEST, checksums=NODE_CHECKSUMS, dawn=DAWN_RELEASES, chrome=CHROME_VERSIONS, hasher=None, options=None,
		  measure=None):
	return update_web_versions.build_versions(release_map, manifest, lambda version: checksums, dawn, chrome, hasher or Hasher(), options, measure)


def without_asset(releases, tag, part):
	releases = copy.deepcopy(releases)
	for release in releases:
		if release["tag_name"] == tag:
			release["assets"] = [asset for asset in release["assets"] if part not in asset["name"]]
	return releases


class EmscriptenTest(unittest.TestCase):

	def test_each_host_gets_its_archive(self):
		emscripten = build()["emscripten"]
		commit = "9146b21a8350e85c9934cf570f7a6ceb7470623b"
		self.assertEqual((emscripten["version"], emscripten["commit"]), ("7.0.1", commit))
		self.assertEqual(emscripten["hosts"]["windows"]["url"], f"{BUILDS}win/{commit}/wasm-binaries.zip")
		self.assertEqual(emscripten["hosts"]["linux"]["url"], f"{BUILDS}linux/{commit}/wasm-binaries.tar.xz")
		self.assertEqual(emscripten["hosts"]["macos"]["url"], f"{BUILDS}mac/{commit}/wasm-binaries-arm64.tar.xz")
		self.assertEqual(sorted(emscripten["hosts"]), ["linux", "macos", "windows"])

	def test_entry_has_the_computed_size_and_hash(self):
		url = f"{BUILDS}win/9146b21a8350e85c9934cf570f7a6ceb7470623b/wasm-binaries.zip"
		self.assertEqual(build()["emscripten"]["hosts"]["windows"], {"url": url, "size": 179, "sha256": published(url)})

	def test_named_release_is_taken(self):
		emscripten = build(options={"emscripten": "7.0.0"})["emscripten"]
		self.assertEqual((emscripten["version"], emscripten["commit"]), ("7.0.0", "6afbd83493d647051772d491124187d4e9a0cda9"))

	def test_version_outside_the_map_is_refused(self):
		hasher = Hasher()
		with self.assertRaisesRegex(RuntimeError, "Emscripten 9.9.9 isn't in the release map"):
			build(hasher=hasher, options={"emscripten": "9.9.9"})
		self.assertEqual(hasher.calls, [])

	def test_kept_archive_names_have_the_version(self):
		hasher = Hasher()
		build(hasher=hasher)
		names = [name for _, name, _, _ in hasher.calls]
		self.assertIn("7.0.1-wasm-binaries.zip", names)
		self.assertIn("7.0.1-wasm-binaries.tar.xz", names)
		self.assertIn("7.0.1-wasm-binaries-arm64.tar.xz", names)
		self.assertIn("158.0.8127.107-chrome-win64.zip", names)
		self.assertIn("158.0.8127.107-chrome-mac-arm64.zip", names)
		self.assertIn("node-v24.19.0-win-x64.zip", names)
		self.assertIn("node-v24.19.0-darwin-arm64.tar.gz", names)
		self.assertIn(f"dawn-{NEW_COMMIT}-LICENSE", names)


class InstallerToolsTest(unittest.TestCase):

	def test_node_and_python_follow_the_installers_pairing(self):
		versions = build()
		self.assertEqual((versions["node"]["version"], versions["python"]["version"]), ("24.19.0", "3.13.3"))
		manifest = copy.deepcopy(MANIFEST)
		manifest["sdks"][2]["deps"] = ["node-26.1.0-64bit", "python-3.14.1-64bit", "releases-%releases-tag%-64bit"]
		manifest["tools"].append({"id": "python", "version": "3.14.1", "bitness": 64, "arch": "x86_64", "url_windows": "python-3.14.1-0-win-amd64.zip"})
		manifest["tools"].append({"id": "python", "version": "3.14.1", "bitness": 64, "arch": "arm64", "url_macos": "python-3.14.1-0-macos-arm64.tar.gz"})
		checksums = NODE_CHECKSUMS.replace("24.19.0", "26.1.0")
		versions = build(manifest=manifest, checksums=checksums)
		self.assertEqual((versions["node"]["version"], versions["python"]["version"]), ("26.1.0", "3.14.1"))
		self.assertEqual(versions["node"]["hosts"]["linux"]["url"], "https://nodejs.org/dist/v26.1.0/node-v26.1.0-linux-x64.tar.xz")

	def test_manifest_without_a_pairing_is_named(self):
		manifest = copy.deepcopy(MANIFEST)
		manifest["sdks"][2]["deps"] = ["python-3.13.3-64bit", "releases-%releases-tag%-64bit"]
		with self.assertRaisesRegex(RuntimeError, "installer manifest pairs no node with its releases"):
			build(manifest=manifest)

	def test_node_hash_is_the_published_one(self):
		hasher = Hasher()
		node = build(hasher=hasher)["node"]
		url = NODE + "node-v24.19.0-win-x64.zip"
		self.assertEqual(node["hosts"]["windows"], {"url": url, "size": 179, "sha256": published(url)})
		self.assertIn((url, "node-v24.19.0-win-x64.zip", None, published(url)), hasher.calls)
		self.assertTrue(node["hosts"]["linux"]["url"].endswith("node-v24.19.0-linux-x64.tar.xz"))

	def test_node_archive_without_a_checksum_is_named(self):
		checksums = "\n".join(line for line in NODE_CHECKSUMS.splitlines() if "win-x64" not in line)
		hasher = Hasher()
		with self.assertRaisesRegex(RuntimeError, "Node 24.19.0 lists no SHA-256 for node-v24.19.0-win-x64.zip"):
			build(checksums=checksums, hasher=hasher)
		self.assertEqual(hasher.calls, [])

	def test_python_is_the_installers_windows_and_macos_archives(self):
		python = build()["python"]
		self.assertEqual(sorted(python["hosts"]), ["macos", "windows"])
		self.assertEqual(python["hosts"]["macos"]["url"], BUILDS + "deps/python-3.13.3-0-macos-arm64.tar.gz")
		self.assertEqual(python["hosts"]["windows"]["url"], BUILDS + "deps/python-3.13.3-0-win-amd64.zip")

	def test_python_without_a_windows_archive_is_named(self):
		manifest = copy.deepcopy(MANIFEST)
		manifest["tools"][2]["arch"] = "arm64"
		hasher = Hasher()
		with self.assertRaisesRegex(RuntimeError, "installer manifest has no url_windows of python 3.13.3"):
			build(manifest=manifest, hasher=hasher)
		self.assertEqual(hasher.calls, [])


class DawnTest(unittest.TestCase):

	def test_newest_published_release_is_taken(self):
		dawn = build()["dawn"]
		self.assertEqual((dawn["tag"], dawn["commit"]), ("v20261203.214319", NEW_COMMIT))
		self.assertEqual(dawn["hosts"]["windows"]["url"], f"{DAWN}v20261203.214319/Dawn-{NEW_COMMIT}-windows-latest-Release.tar.gz")
		self.assertEqual(dawn["hosts"]["linux"]["url"], f"{DAWN}v20261203.214319/Dawn-{NEW_COMMIT}-ubuntu-latest-Release.tar.gz")
		self.assertEqual(dawn["hosts"]["macos"]["url"], f"{DAWN}v20261203.214319/Dawn-{NEW_COMMIT}-macos-latest-Release.tar.gz")
		self.assertEqual(dawn["bindings"]["url"], f"{DAWN}v20261203.214319/emdawnwebgpu_pkg-v20261203.214319.zip")

	def test_named_release_is_taken(self):
		dawn = build(options={"dawn": "v20261202.174758"})["dawn"]
		self.assertEqual((dawn["tag"], dawn["commit"]), ("v20261202.174758", OLD_COMMIT))
		with self.assertRaisesRegex(RuntimeError, "Dawn release v20200101.000000 was not found"):
			build(options={"dawn": "v20200101.000000"})

	def test_githubs_size_and_digest_reach_the_download_check(self):
		hasher = Hasher()
		dawn = build(hasher=hasher)["dawn"]
		url = f"{DAWN}v20261203.214319/Dawn-{NEW_COMMIT}-windows-latest-Release.tar.gz"
		self.assertIn((url, f"Dawn-{NEW_COMMIT}-windows-latest-Release.tar.gz", 109, published(url)), hasher.calls)
		self.assertEqual(dawn["hosts"]["windows"], {"url": url, "size": 109, "sha256": published(url)})
		self.assertEqual(dawn["bindings"]["size"], 134)

	def test_release_without_bindings_fails_with_the_assets_name(self):
		hasher = Hasher()
		with self.assertRaisesRegex(RuntimeError, r"Dawn v20261203.214319 has no asset named like 'emdawnwebgpu_pkg-v20261203\\.214319\\.zip'"):
			build(dawn=without_asset(DAWN_RELEASES, "v20261203.214319", "emdawnwebgpu_pkg"), hasher=hasher)
		self.assertEqual(hasher.calls, [])

	def test_release_without_a_hosts_archive_fails(self):
		with self.assertRaisesRegex(RuntimeError, "has no asset named like 'Dawn-.*-ubuntu-latest-Release"):
			build(dawn=without_asset(DAWN_RELEASES, "v20261203.214319", "ubuntu-latest-Release"))

	def test_asset_without_a_digest_is_named(self):
		releases = copy.deepcopy(DAWN_RELEASES)
		for asset in releases[1]["assets"]:
			if asset["name"].startswith("emdawnwebgpu_pkg"):
				del asset["digest"]
		with self.assertRaisesRegex(RuntimeError, "lists no SHA-256 for emdawnwebgpu_pkg-v20261203.214319.zip"):
			build(dawn=releases)

	def test_archives_of_two_commits_are_refused(self):
		releases = copy.deepcopy(DAWN_RELEASES)
		for asset in releases[1]["assets"]:
			if "ubuntu-latest-Release" in asset["name"]:
				asset["name"] = f"Dawn-{OLD_COMMIT}-ubuntu-latest-Release.tar.gz"
		with self.assertRaisesRegex(RuntimeError, "Dawn v20261203.214319 has archives of 2 commits"):
			build(dawn=releases)

	def test_license_is_read_at_the_releases_commit(self):
		self.assertEqual(build()["dawn"]["license"]["url"], f"https://raw.githubusercontent.com/google/dawn/{NEW_COMMIT}/LICENSE")

	def test_no_release_fails(self):
		with self.assertRaisesRegex(RuntimeError, "Dawn has no release"):
			build(dawn=[DAWN_RELEASES[0]])


class ChromeTest(unittest.TestCase):

	def test_stable_channel_is_taken_for_each_host(self):
		chrome = build()["test"]["chrome"]
		self.assertEqual(chrome["version"], "158.0.8127.107")
		self.assertEqual(chrome["hosts"]["windows"]["url"], CHROME + "win64/chrome-win64.zip")
		self.assertEqual(chrome["hosts"]["linux"]["url"], CHROME + "linux64/chrome-linux64.zip")
		self.assertEqual(chrome["hosts"]["macos"]["url"], CHROME + "mac-arm64/chrome-mac-arm64.zip")

	def test_missing_platform_is_named(self):
		versions = copy.deepcopy(CHROME_VERSIONS)
		downloads = versions["channels"]["Stable"]["downloads"]
		downloads["chrome"] = [download for download in downloads["chrome"] if download["platform"] != "linux64"]
		with self.assertRaisesRegex(RuntimeError, "Chrome for Testing 158.0.8127.107 has no archive for linux64"):
			build(chrome=versions)


class FloorTest(unittest.TestCase):

	def test_floor_is_the_scripts(self):
		floor = build()["floor"]
		self.assertEqual((floor["chrome"], floor["firefox"], floor["safari"]), (137, 153, 27))
		self.assertRegex(floor["read"], r"^\d{4}-\d{2}-\d{2}$")


class KeptTest(unittest.TestCase):

	def test_each_host_entry_gets_the_bytes_its_fetch_extracts(self):
		calls = []

		def measure(url, key, top, kept):
			calls.append((url, key, top))
			return 7 if kept else 100

		versions = build(measure=measure)
		license = versions["dawn"]["license"]["size"]
		for host in update_web_versions.HOSTS:
			self.assertEqual(versions["emscripten"]["hosts"][host]["kept"], 7, host)
			self.assertEqual(versions["node"]["hosts"][host]["kept"], 7, host)
			self.assertEqual(versions["dawn"]["hosts"][host]["kept"], 7 + license, host)
			self.assertNotIn("kept", versions["test"]["chrome"]["hosts"][host])
		self.assertEqual(versions["python"]["hosts"]["windows"]["kept"], 100)
		self.assertEqual(versions["dawn"]["bindings"]["kept"], 100)
		self.assertIn((versions["dawn"]["hosts"]["linux"]["url"], NEW_COMMIT, versions["dawn"]["hosts"]["linux"]["url"].rsplit("/", 1)[1][:-7] + "/"),
					  calls)

	def test_no_measure_writes_no_kept(self):
		self.assertNotIn("kept", build()["emscripten"]["hosts"]["windows"])


class ArchiveHasherTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.source = self.root / "source"
		self.source.mkdir()
		self.kept = self.root / "kept"
		self.kept.mkdir()
		self.archive = self.source / "wasm-binaries.zip"
		self.archive.write_bytes(b"archive bytes")
		self.digest = hashlib.sha256(b"archive bytes").hexdigest()
		hasher = update_web_versions.make_archive_hasher(self.kept)

		def quiet(url, name, size, sha256):
			with contextlib.redirect_stdout(io.StringIO()):
				return hasher(url, name, size, sha256)

		self.hash_archive = quiet

	def test_download_is_hashed_and_kept_under_its_name(self):
		self.assertEqual(self.hash_archive(self.archive.as_uri(), "7.0.1-wasm-binaries.zip", None, None), (self.digest, 13))
		self.assertEqual((self.kept / "7.0.1-wasm-binaries.zip").read_bytes(), b"archive bytes")

	def test_kept_archive_is_not_downloaded_again(self):
		self.hash_archive(self.archive.as_uri(), "7.0.1-wasm-binaries.zip", 13, None)
		self.archive.unlink()
		self.assertEqual(self.hash_archive(self.archive.as_uri(), "7.0.1-wasm-binaries.zip", 13, self.digest), (self.digest, 13))

	def test_another_versions_archive_is_downloaded(self):
		self.hash_archive(self.archive.as_uri(), "7.0.1-wasm-binaries.zip", None, None)
		self.archive.write_bytes(b"newer archive")
		digest, size = self.hash_archive(self.archive.as_uri(), "7.0.2-wasm-binaries.zip", None, None)
		self.assertEqual((digest, size), (hashlib.sha256(b"newer archive").hexdigest(), 13))

	def test_digest_other_than_the_published_one_fails(self):
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch for .*wasm-binaries.zip\n  published " + "0" * 64):
			self.hash_archive(self.archive.as_uri(), "tool.zip", 13, "0" * 64)

	def test_wrong_size_fails(self):
		with self.assertRaisesRegex(RuntimeError, "is 13 bytes \\(14 expected\\)"):
			self.hash_archive(self.archive.as_uri(), "tool.zip", 14, None)

	def test_mismatch_stops_a_whole_run(self):
		releases = copy.deepcopy(DAWN_RELEASES)
		bindings = self.source / "emdawnwebgpu_pkg-v20261203.214319.zip"
		bindings.write_bytes(b"bindings")
		for asset in releases[1]["assets"]:
			if asset["name"].startswith("emdawnwebgpu_pkg"):
				asset["browser_download_url"] = bindings.as_uri()
				asset["size"] = 8

		def hasher(url, name, size, sha256):
			return self.hash_archive(url, name, size, sha256) if url.startswith("file:") else (sha256 or published(url), size or 179)

		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch for .*emdawnwebgpu_pkg-v20261203.214319.zip"):
			build(dawn=releases, hasher=hasher)


class NoticesTest(unittest.TestCase):

	def tools(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		emscripten = root / "emscripten" / "7.0.1" / "emscripten"
		for relative in update_web_versions.NOTICES[0][2]:
			(emscripten / relative).parent.mkdir(parents=True, exist_ok=True)
			(emscripten / relative).write_bytes(f"text of {relative}\r\nline 2\r\n".encode("utf-8"))
		bindings = root / "emdawnwebgpu" / "v20261203.214319"
		(bindings / "webgpu" / "src").mkdir(parents=True)
		(bindings / "webgpu" / "src" / "LICENSE").write_bytes(b"bindings license\n")
		(bindings / "webgpu" / "include" / "webgpu").mkdir(parents=True)
		(bindings / "webgpu" / "include" / "webgpu" / "webgpu.h").write_bytes(b"// BSD 3-Clause License\n//\n// Copyright (c) 2019\n\n#ifndef WEBGPU_H_\n")
		return root

	def test_each_notice_has_its_version_and_a_section_per_file(self):
		root = self.tools()
		written = update_web_versions.write_notices(build(), root, root)
		self.assertEqual([path.name for path in written], ["Web-emscripten-NOTICE.txt", "Web-emdawnwebgpu-NOTICE.txt"])
		emscripten = written[0].read_bytes()
		self.assertTrue(emscripten.startswith(b"Emscripten 7.0.1\n\n==== LICENSE ====\n\ntext of LICENSE\nline 2\n\n==== system/lib/libc/musl/COPYRIGHT"))
		self.assertNotIn(b"\r", emscripten)
		self.assertEqual(emscripten.count(b"\n==== "), len(update_web_versions.NOTICES[0][2]))

	def test_header_gives_its_leading_comment(self):
		root = self.tools()
		bindings = update_web_versions.write_notices(build(), root, root)[1].read_bytes()
		self.assertIn(b"==== webgpu/include/webgpu/webgpu.h ====\n\nBSD 3-Clause License\n\nCopyright (c) 2019\n", bindings)
		self.assertNotIn(b"WEBGPU_H_", bindings)
		self.assertTrue(bindings.startswith(b"Emdawnwebgpu v20261203.214319\n"))

	def test_missing_file_is_named(self):
		root = self.tools()
		(root / "emscripten" / "7.0.1" / "emscripten" / "system" / "lib" / "libunwind" / "LICENSE.TXT").unlink()
		with self.assertRaisesRegex(RuntimeError, "libunwind.LICENSE.TXT was not found"):
			update_web_versions.write_notices(build(), root, root)


class WriteTest(unittest.TestCase):

	def test_versions_are_written_with_tabs_and_line_feeds(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		path = root / "Toolchains" / "WebVersions.json"
		update_web_versions.write_versions(path, build())
		data = path.read_bytes()
		self.assertNotIn(b"\r", data)
		self.assertIn(b'\n\t"floor": {\n\t\t"read": ', data)
		self.assertTrue(data.endswith(b"}\n"))
		self.assertEqual(json.loads(data)["emscripten"]["version"], "7.0.1")

	def test_two_runs_write_the_same_text(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		update_web_versions.write_versions(root / "first.json", build())
		update_web_versions.write_versions(root / "second.json", build())
		self.assertEqual((root / "first.json").read_bytes(), (root / "second.json").read_bytes())
		self.assertEqual(list(json.loads((root / "first.json").read_bytes())), ["floor", "emscripten", "node", "python", "dawn", "test"])

	def test_preserves_custom_macos_tint_archive_for_same_commit(self):
		custom = {
			"url": f"https://github.com/SkutteOleg/Shalltear/releases/download/prebuilt-macos-web-1/Dawn-{NEW_COMMIT}-macos-arm64-Release.tar.gz",
			"size": 2108104,
			"sha256": "d3c9484d6c6561ce37bf16088d4761dea37a93c56ab29882221757092e675d61",
			"kept": 6018631,
		}
		previous = {"dawn": {"commit": NEW_COMMIT, "hosts": {"macos": custom}}}
		measured = []
		versions = update_web_versions.build_versions(
			RELEASE_MAP, MANIFEST, lambda version: NODE_CHECKSUMS, DAWN_RELEASES, CHROME_VERSIONS, Hasher(),
			measure=lambda url, key, top, kept: (measured.append(url), 123)[1], previous=previous,
		)
		self.assertEqual(versions["dawn"]["hosts"]["macos"], custom)
		self.assertNotIn(custom["url"], measured)


if __name__ == "__main__":
	unittest.main()
