#!/usr/bin/env python3
"""Unit tests for Scripts/setup_ccache.py."""

import hashlib
import io
import os
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

import setup_ccache


class SetupCCacheTest(unittest.TestCase):

	def setUp(self):
		self.tmp = tempfile.TemporaryDirectory()
		self.root = Path(self.tmp.name)

	def tearDown(self):
		self.tmp.cleanup()

	def test_all_host_assets_have_sha256_and_expected_binary(self):
		self.assertEqual(sorted(setup_ccache.ASSETS), ["linux", "macos", "windows"])
		for host, asset in setup_ccache.ASSETS.items():
			self.assertEqual(len(asset["sha256"]), 64, host)
			self.assertTrue(asset["url"].endswith(asset["name"]), host)
			self.assertEqual(asset["exe"], "ccache.exe" if host == "windows" else "ccache")

	def test_extract_zip_and_tar_binary(self):
		zip_path = self.root / "ccache.zip"
		with zipfile.ZipFile(zip_path, "w") as zf:
			zf.writestr("ccache-4.14.4/ccache.exe", b"mz-fake")
		exe = setup_ccache.extract_binary(zip_path, "ccache.exe", self.root / "win-bin")
		self.assertEqual(exe.read_bytes(), b"mz-fake")

		tar_path = self.root / "ccache.tar.gz"
		with tarfile.open(tar_path, "w:gz") as tf:
			data = b"elf-fake"
			info = tarfile.TarInfo("ccache-4.14.4/ccache")
			info.size = len(data)
			tf.addfile(info, io.BytesIO(data))
		unix = setup_ccache.extract_binary(tar_path, "ccache", self.root / "unix-bin")
		self.assertEqual(unix.read_bytes(), b"elf-fake")
		if os.name != "nt":
			self.assertTrue(os.access(unix, os.X_OK))

	def test_ensure_archive_reuses_valid_cached_archive(self):
		archives = self.root / "archives"
		archives.mkdir()
		payload = b"cached-archive-bytes"
		cached = archives / "ccache-test.tar.gz"
		cached.write_bytes(payload)
		asset = {
			"name": cached.name,
			"url": "https://invalid.example/unused",
			"sha256": hashlib.sha256(payload).hexdigest(),
			"exe": "ccache",
		}
		found = setup_ccache.ensure_archive(asset, archives, self.root / "work")
		self.assertEqual(found, cached)

	def test_render_config_sets_content_check_and_pch_sloppiness(self):
		text = setup_ccache.render_config(self.root, "900M")
		self.assertIn("compiler_check = content\n", text)
		self.assertIn("compression = true\n", text)
		self.assertIn("hash_dir = false\n", text)
		self.assertIn("max_size = 900M\n", text)
		self.assertIn("pch_defines", text)
		self.assertIn("include_file_mtime", text)

	def test_export_github_env_writes_path_and_launchers(self):
		path_file = self.root / "github_path"
		env_file = self.root / "github_env"
		bin_dir = self.root / "bin"
		cache_dir = self.root / "cache"
		bin_dir.mkdir()
		cache_dir.mkdir()
		binary = bin_dir / "ccache"
		setup_ccache.export_github_env(bin_dir, cache_dir, binary, {
			"GITHUB_PATH": str(path_file),
			"GITHUB_ENV": str(env_file),
		})
		self.assertEqual(path_file.read_text(encoding="utf-8").strip(), str(bin_dir.resolve()))
		env_text = env_file.read_text(encoding="utf-8")
		self.assertIn(f"CCACHE_DIR={cache_dir.resolve()}\n", env_text)
		self.assertIn(f"SHALLTEAR_COMPILER_LAUNCHER={binary.resolve()}\n", env_text)
		self.assertNotIn("CMAKE_C_COMPILER_LAUNCHER", env_text)
		self.assertNotIn("CMAKE_CXX_COMPILER_LAUNCHER", env_text)

	def test_build_sdk_launcher_cmake_args_reads_env(self):
		import build_sdk
		from unittest import mock

		with mock.patch.dict(os.environ, {}, clear=True):
			self.assertEqual(build_sdk.launcher_cmake_args(include_objcxx=True), [])
		with mock.patch.dict(os.environ, {"SHALLTEAR_COMPILER_LAUNCHER": "/opt/bin/ccache"}, clear=True):
			self.assertEqual(build_sdk.launcher_cmake_args(include_objcxx=False), [
				"-DCMAKE_C_COMPILER_LAUNCHER=/opt/bin/ccache",
				"-DCMAKE_CXX_COMPILER_LAUNCHER=/opt/bin/ccache",
			])
			self.assertEqual(build_sdk.launcher_cmake_args(include_objcxx=True), [
				"-DCMAKE_C_COMPILER_LAUNCHER=/opt/bin/ccache",
				"-DCMAKE_CXX_COMPILER_LAUNCHER=/opt/bin/ccache",
				"-DCMAKE_OBJCXX_COMPILER_LAUNCHER=/opt/bin/ccache",
			])


if __name__ == "__main__":
	unittest.main()
