import contextlib
import hashlib
import io
import json
import shutil
import sys
import tarfile
import tempfile
import unittest
import zipfile
import os
from unittest import mock
from pathlib import Path

import android_pack
import fetch_prebuilt
import update_dotnet_pin

VERSION = "9.9.100"
DOTNET = "dotnet.exe" if fetch_prebuilt.HOST_IS_WINDOWS else "dotnet"
RID = fetch_prebuilt.DOTNET_HOST_RID


class DotNetFetchTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.prebuilt = self.root / "Prebuilt"
		self.sdk = self.prebuilt / "dotnet" / VERSION
		self.lld = self.prebuilt / "llvm-mingw" / "bin" / "ld.lld.exe"
		self.lld.parent.mkdir(parents=True)
		self.lld.write_bytes(b"linker")
		self.archive = self.root / (f"dotnet-sdk-{VERSION}-{RID}" + (".zip" if fetch_prebuilt.HOST_IS_WINDOWS else ".tar.gz"))
		payload = self.root / "payload"
		(payload / "sdk" / VERSION).mkdir(parents=True)
		(payload / DOTNET).write_bytes(b"host")
		(payload / "sdk" / VERSION / "dotnet.dll").write_bytes(b"cli")
		if fetch_prebuilt.HOST_IS_WINDOWS:
			with zipfile.ZipFile(self.archive, "w") as zf:
				zf.write(payload / DOTNET, DOTNET)
				zf.write(payload / "sdk" / VERSION / "dotnet.dll", f"sdk/{VERSION}/dotnet.dll")
		else:
			with tarfile.open(self.archive, "w:gz") as tar:
				tar.add(payload, ".")
		self.saved = (fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.DOTNET_PIN_PATH, fetch_prebuilt.ARCHIVES_DIR)
		fetch_prebuilt.PREBUILT_DIR = self.prebuilt
		fetch_prebuilt.DOTNET_PIN_PATH = self.root / "DotNetPin.json"
		fetch_prebuilt.ARCHIVES_DIR = None

	def tearDown(self):
		fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.DOTNET_PIN_PATH, fetch_prebuilt.ARCHIVES_DIR = self.saved

	def write_pin(self, digest):
		pin = {"sdkVersion": VERSION, "sdk": {RID: {"url": self.archive.as_uri(), "sha512": digest}}}
		fetch_prebuilt.DOTNET_PIN_PATH.write_text(json.dumps(pin), encoding="utf-8")

	def fetch(self):
		with contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_dotnet()

	def test_wrong_hash_extracts_nothing(self):
		older = self.prebuilt / "dotnet" / "9.9.99"
		older.mkdir(parents=True)
		self.write_pin(hashlib.sha512(b"another archive").hexdigest())
		with self.assertRaisesRegex(RuntimeError, "SHA-512 mismatch"):
			self.fetch()
		self.assertFalse(self.sdk.exists())
		self.assertTrue(older.exists())

	def test_verified_archive_replaces_older_sdk(self):
		older = self.prebuilt / "dotnet" / "9.9.99"
		older.mkdir(parents=True)
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		self.fetch()
		self.assertEqual((self.sdk / DOTNET).read_bytes(), b"host")
		self.assertEqual((self.sdk / "sdk" / VERSION / "dotnet.dll").read_bytes(), b"cli")
		self.assertTrue(fetch_prebuilt.is_current(self.sdk, VERSION))
		self.assertFalse(older.exists())

	def test_build_servers_of_the_older_sdk_are_stopped_before_it_goes(self):
		older = self.prebuilt / "dotnet" / "9.9.99"
		older.mkdir(parents=True)
		(older / DOTNET).write_bytes(b"host")
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		seen = []
		with mock.patch.object(fetch_prebuilt.subprocess, "run", lambda command, **_: seen.append((command, older.exists()))):
			self.fetch()
		self.assertEqual(seen, [([str(older / DOTNET), "build-server", "shutdown"], True)])
		self.assertFalse(older.exists())
		self.assertTrue((self.sdk / DOTNET).exists())

	def test_an_older_sdk_that_cannot_run_is_still_replaced(self):
		older = self.prebuilt / "dotnet" / "9.9.99"
		older.mkdir(parents=True)
		(older / DOTNET).write_bytes(b"not a program")
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		self.fetch()
		self.assertFalse(older.exists())
		self.assertTrue((self.sdk / DOTNET).exists())

	def test_fetched_sdk_is_not_downloaded_again(self):
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		self.fetch()
		self.archive.unlink()
		self.fetch()
		self.assertTrue((self.sdk / DOTNET).exists())

	@unittest.skipUnless(fetch_prebuilt.HOST_IS_WINDOWS, "lld-link is the Windows linker name")
	def test_linker_copy_follows_the_toolchain(self):
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		self.fetch()
		link = self.lld.with_name("lld-link.exe")
		self.assertEqual(link.read_bytes(), b"linker")
		self.lld.write_bytes(b"newer linker")
		self.fetch()
		self.assertEqual(link.read_bytes(), b"newer linker")

	@unittest.skipUnless(fetch_prebuilt.HOST_IS_WINDOWS, "lld-link is the Windows linker name")
	def test_missing_toolchain_stops_before_download(self):
		self.lld.unlink()
		self.write_pin(hashlib.sha512(self.archive.read_bytes()).hexdigest())
		with self.assertRaisesRegex(RuntimeError, "--toolchain"):
			self.fetch()
		self.assertFalse(self.sdk.exists())


class DotNetPacksTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.packages = self.root / "Prebuilt" / "nuget"
		self.saved = (fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.DOTNET_PIN_PATH)
		fetch_prebuilt.PREBUILT_DIR = self.root / "Prebuilt"
		fetch_prebuilt.DOTNET_PIN_PATH = self.root / "DotNetPin.json"
		self.pinned = {"some.pack/1.0.0": hashlib.sha512(b"pack").hexdigest(), "other.pack/1.0.0": hashlib.sha512(b"other").hexdigest()}
		pin = {"sdkVersion": VERSION, "runtimeVersion": "1.0.0", "targetFramework": "net10.0", "packs": self.pinned}
		fetch_prebuilt.DOTNET_PIN_PATH.write_text(json.dumps(pin), encoding="utf-8")
		self.restores = []

	def tearDown(self):
		fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.DOTNET_PIN_PATH = self.saved

	def put(self, name, data):
		package_id, version = name.split("/")
		folder = self.packages / package_id / version
		folder.mkdir(parents=True, exist_ok=True)
		(folder / f"{package_id}.{version}.nupkg").write_bytes(data)

	def fetch(self, restored):
		def restore(dotnet, pin, work, packages):
			self.restores.append(packages)
			for name, data in restored.items():
				self.put(name, data)

		with mock.patch.object(update_dotnet_pin, "restore_player_packs", restore), contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_dotnet_packs()

	def test_a_missing_or_altered_archive_is_stale(self):
		self.put("some.pack/1.0.0", b"pack")
		self.put("other.pack/1.0.0", b"altered")
		self.assertEqual(fetch_prebuilt.stale_packs(self.packages, self.pinned), ["other.pack/1.0.0"])
		self.assertEqual(fetch_prebuilt.stale_packs(self.root / "nowhere", self.pinned), ["other.pack/1.0.0", "some.pack/1.0.0"])

	def test_restored_packs_are_not_restored_again(self):
		self.put("some.pack/1.0.0", b"pack")
		self.put("other.pack/1.0.0", b"other")
		self.fetch({})
		self.assertEqual(self.restores, [])

	def test_a_missing_pack_is_restored_into_the_checkout(self):
		self.put("some.pack/1.0.0", b"pack")
		self.fetch({"other.pack/1.0.0": b"other"})
		self.assertEqual(self.restores, [self.packages])

	def test_a_restore_with_another_hash_fails(self):
		with self.assertRaisesRegex(RuntimeError, "other.pack/1.0.0, some.pack/1.0.0 don't match"):
			self.fetch({"some.pack/1.0.0": b"tampered", "other.pack/1.0.0": b"tampered"})


class AndroidFetchTest(unittest.TestCase):

	EXE = ".exe" if fetch_prebuilt.HOST_IS_WINDOWS else ""
	HOST = fetch_prebuilt.HOST
	SYSROOT = f"toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/sysroot"
	TOOL_MODE = 0o100755 << 16
	LINK_MODE = 0o120777 << 16

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.prebuilt = self.root / "Prebuilt"
		self.android = self.prebuilt / "android"
		self.archives = self.root / "archives"
		self.archives.mkdir()
		clang = self.prebuilt / "llvm-mingw" / "bin" / ("clang" + self.EXE)
		clang.parent.mkdir(parents=True)
		clang.write_bytes(b"compiler")
		self.saved = (fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.ANDROID_VERSIONS_PATH, fetch_prebuilt.ARCHIVES_DIR)
		fetch_prebuilt.PREBUILT_DIR = self.prebuilt
		fetch_prebuilt.ANDROID_VERSIONS_PATH = self.root / "AndroidVersions.json"
		fetch_prebuilt.ARCHIVES_DIR = None
		self.packs = []
		self.ndk_entries = [
			(f"android-ndk-r30/{self.SYSROOT}/usr/include/android/api-level.h", b"header", 0),
			(f"android-ndk-r30/{self.SYSROOT}/usr/lib/aarch64-linux-android/33/libc.so", b"stub", 0),
			(f"android-ndk-r30/{self.SYSROOT}/usr/lib/arm-linux-androideabi/33/libc.so", b"stub", 0),
			(f"android-ndk-r30/toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/bin/clang{self.EXE}", b"google's compiler", self.TOOL_MODE),
			(f"android-ndk-r30/toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/lib/clang/21/lib/linux/aarch64/lldb-server", b"server", self.TOOL_MODE),
			(f"android-ndk-r30/toolchains/llvm/prebuilt/{android_pack.HOST_TAG}/lib/clang/21/lib/linux/arm/lldb-server", b"server", self.TOOL_MODE),
			("android-ndk-r30/simpleperf/report.py", b"profiler", 0),
			("android-ndk-r30/build/cmake/android.toolchain.cmake", b"cmake", 0),
			("android-ndk-r30/NOTICE", b"notice", 0),
			("android-ndk-r30/source.properties", b"Pkg.Revision = 30.0.100", 0),
		]
		self.write_versions()

	def tearDown(self):
		fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.ANDROID_VERSIONS_PATH, fetch_prebuilt.ARCHIVES_DIR = self.saved

	def make_zip(self, name, entries):
		path = self.archives / name
		with zipfile.ZipFile(path, "w") as zf:
			for entry, data, mode in entries:
				info = zipfile.ZipInfo(entry)
				info.external_attr = mode
				zf.writestr(info, data)
		return path

	def make_jdk(self):
		if fetch_prebuilt.HOST_IS_WINDOWS:
			return self.make_zip("jdk.zip", [("jdk-21.0.9+10/bin/javac.exe", b"javac", 0)])
		sub = Path("jdk-21.0.9+10") / "Contents" / "Home" / "bin" if fetch_prebuilt.HOST_IS_MACOS else Path("jdk-21.0.9+10") / "bin"
		payload = self.root / "payload" / sub
		payload.mkdir(parents=True, exist_ok=True)
		(payload / "javac").write_bytes(b"javac")
		path = self.archives / "jdk.tar.gz"
		with tarfile.open(path, "w:gz") as tar:
			tar.add(self.root / "payload" / "jdk-21.0.9+10", "jdk-21.0.9+10")
		return path

	def entry(self, path, digest=None):
		return {"url": path.as_uri(), "size": path.stat().st_size, "sha256": digest or hashlib.sha256(path.read_bytes()).hexdigest()}

	def write_versions(self, ndk_digest=None):
		ndk = self.make_zip("ndk.zip", self.ndk_entries)
		tools = self.make_zip("build-tools.zip", [("android-17/aapt2" + self.EXE, b"aapt2", self.TOOL_MODE), ("android-17/lib/d8.jar", b"d8", 0)])
		platform = self.make_zip("platform.zip", [("android-36/android.jar", b"platform", 0)])
		platform_tools = self.make_zip("platform-tools.zip", [("platform-tools/adb" + self.EXE, b"adb", self.TOOL_MODE)])
		bundletool = self.archives / "bundletool-all-1.18.3.jar"
		bundletool.write_bytes(b"bundletool")
		layer = self.make_zip("android-binaries-1.4.363.1.zip", [
			("android-binaries-1.4.363.1/arm64-v8a/libVkLayer_khronos_validation.so", b"layer arm64", 0),
			("android-binaries-1.4.363.1/x86_64/libVkLayer_khronos_validation.so", b"layer x64", 0),
			("android-binaries-1.4.363.1/armeabi-v7a/libVkLayer_khronos_validation.so", b"layer arm", 0),
		])
		emulator = self.make_zip("emulator.zip", [("emulator/emulator" + self.EXE, b"emulator", self.TOOL_MODE), ("emulator/lib/hw.ini", b"hw", 0)])
		gradle = self.make_zip("gradle-9.9.1-bin.zip", [("gradle-9.9.1/bin/gradle", b"launcher", self.TOOL_MODE), ("gradle-9.9.1/bin/gradle.bat", b"batch", 0),
														("gradle-9.9.1/lib/gradle-launcher-9.9.1.jar", b"jar", 0)])
		images = []
		for api, tag, page_size, kind in ((33, "aosp_atd", 4096, "aosp_atd"), (36, "google_apis_ps16k", 16384, "google_apis")):
			folder = self.archives / "sys-img" / kind
			folder.mkdir(parents=True, exist_ok=True)
			image = folder / f"x86_64-{api}_r02.zip"
			with zipfile.ZipFile(image, "w") as zf:
				zf.writestr("x86_64/system.img", f"system {api}")
				zf.writestr("x86_64/source.properties", f"AndroidVersion.ApiLevel={api}")
			images.append(dict({"path": f"system-images;android-{api};{tag};x86_64", "api": api, "tag": tag, "abi": "x86_64",
								"pageSize": page_size, "revision": 2}, **self.entry(image)))
		versions = {
			"minAPI": 33,
			"abis": ["arm64-v8a", "x86_64"],
			"license": {"id": "android-sdk-license", "acceptedHash": "1234abcd"},
			"ndk": {"version": "30.0.100", "hosts": {self.HOST: self.entry(ndk, ndk_digest)}},
			"buildTools": {"version": "37.0.0", "hosts": {self.HOST: self.entry(tools)}},
			"platformTools": {"version": "37.0.3", "hosts": {self.HOST: self.entry(platform_tools)}},
			"platform": dict({"api": 36, "revision": 2}, **self.entry(platform)),
			"jdk": {"version": "21.0.9+10", "line": 21, "hosts": {self.HOST: self.entry(self.make_jdk())}},
			"bundletool": dict({"version": "1.18.3"}, **self.entry(bundletool)),
			"validationLayer": dict({"version": "1.4.363.1"}, **self.entry(layer)),
			"gradle": dict({"version": "9.9.1"}, **self.entry(gradle)),
			"androidGradlePlugin": {"version": "9.5.1"},
			"llvm": {"version": "23.1.1", "url": "https://example.invalid/llvm.tar.xz", "sha256": "00"},
			"test": {"emulator": {"version": "37.3.10", "hosts": {self.HOST: self.entry(emulator)}}, "systemImages": images},
		}
		fetch_prebuilt.ANDROID_VERSIONS_PATH.write_text(json.dumps(versions), encoding="utf-8")

	def fetch(self, jobs=None):
		def build(prebuilt, versions, fetch_archive, clang, jobs):
			self.packs.append((prebuilt, versions["ndk"]["version"], clang.name, jobs))

		with mock.patch.object(android_pack, "build", build), contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_android(jobs)

	def test_no_flag_fetches_nothing_and_fails(self):
		output = io.StringIO()
		with mock.patch("sys.argv", ["fetch_prebuilt.py", "--skip-dxc", "--android"]), contextlib.redirect_stdout(output):
			self.assertEqual(fetch_prebuilt.main(), 1)
		self.assertIn("Android SDK license was not accepted. Read https://developer.android.com/studio/terms", output.getvalue())
		self.assertFalse(self.android.exists())

	def test_tools_land_in_the_layout_googles_tools_expect(self):
		self.fetch()
		ndk = self.android / "ndk" / "30.0.100"
		self.assertEqual((ndk / self.SYSROOT / "usr" / "include" / "android" / "api-level.h").read_bytes(), b"header")
		self.assertEqual((ndk / "source.properties").read_bytes(), b"Pkg.Revision = 30.0.100")
		self.assertEqual((self.android / "build-tools" / "37.0.0" / ("aapt2" + self.EXE)).read_bytes(), b"aapt2")
		self.assertEqual((self.android / "build-tools" / "37.0.0" / "lib" / "d8.jar").read_bytes(), b"d8")
		self.assertEqual((self.android / "platforms" / "android-36" / "android.jar").read_bytes(), b"platform")
		self.assertEqual((self.android / "platform-tools" / ("adb" + self.EXE)).read_bytes(), b"adb")
		self.assertEqual((self.android / "jdk" / "21.0.9+10" / "bin" / ("javac" + self.EXE)).read_bytes(), b"javac")
		self.assertEqual((self.android / "bundletool" / "bundletool-all-1.18.3.jar").read_bytes(), b"bundletool")

	def test_only_the_sysroot_and_device_tools_leave_the_ndk(self):
		self.fetch()
		ndk = self.android / "ndk" / "30.0.100"
		prebuilt = ndk / "toolchains" / "llvm" / "prebuilt" / android_pack.HOST_TAG
		self.assertFalse((prebuilt / "bin").exists())
		self.assertFalse((ndk / "build").exists())
		self.assertTrue((prebuilt / "lib" / "clang" / "21" / "lib" / "linux" / "aarch64" / "lldb-server").is_file())
		self.assertFalse((prebuilt / "lib" / "clang" / "21" / "lib" / "linux" / "arm").exists())
		self.assertTrue((ndk / "simpleperf" / "report.py").is_file())
		self.assertTrue((ndk / self.SYSROOT / "usr" / "lib" / "aarch64-linux-android" / "33" / "libc.so").is_file())
		self.assertFalse((ndk / self.SYSROOT / "usr" / "lib" / "arm-linux-androideabi").exists())

	def test_validation_layer_has_the_listed_abis_only(self):
		self.fetch()
		layer = self.android / "validation-layer" / "1.4.363.1"
		self.assertEqual((layer / "arm64-v8a" / "libVkLayer_khronos_validation.so").read_bytes(), b"layer arm64")
		self.assertEqual((layer / "x86_64" / "libVkLayer_khronos_validation.so").read_bytes(), b"layer x64")
		self.assertFalse((layer / "armeabi-v7a").exists())

	def test_license_file_has_the_accepted_hash(self):
		self.fetch()
		self.assertEqual((self.android / "licenses" / "android-sdk-license").read_text(encoding="ascii").split(), ["1234abcd"])

	def test_wrong_hash_extracts_nothing(self):
		self.write_versions(ndk_digest=hashlib.sha256(b"another archive").hexdigest())
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
			self.fetch()
		self.assertFalse((self.android / "ndk").exists())
		self.assertEqual(self.packs, [])

	def test_second_run_downloads_nothing(self):
		self.fetch()
		shutil.rmtree(self.archives)
		self.fetch()
		self.assertTrue((self.android / "platform-tools" / ("adb" + self.EXE)).is_file())

	def test_pack_is_built_after_the_tools(self):
		self.fetch(jobs=3)
		self.assertEqual(self.packs, [(self.prebuilt, "30.0.100", "clang" + self.EXE, 3)])

	def test_missing_toolchain_stops_before_download(self):
		shutil.rmtree(self.prebuilt / "llvm-mingw")
		with self.assertRaisesRegex(RuntimeError, "--toolchain"):
			self.fetch()
		self.assertFalse(self.android.exists())

	def test_archive_layout_change_is_named(self):
		self.ndk_entries = [entry for entry in self.ndk_entries if not entry[0].endswith("api-level.h")]
		self.write_versions()
		with self.assertRaisesRegex(RuntimeError, "api-level.h not found in the Android NDK sysroot archive"):
			self.fetch()
		self.assertFalse(fetch_prebuilt.is_current(self.android / "ndk" / "30.0.100", "30.0.100"))

	@unittest.skipIf(fetch_prebuilt.HOST_IS_WINDOWS, "Windows has no executable bit")
	def test_tools_keep_the_archives_modes(self):
		self.fetch()
		self.assertTrue(os.access(self.android / "build-tools" / "37.0.0" / "aapt2", os.X_OK))
		self.assertTrue(os.access(self.android / "platform-tools" / "adb", os.X_OK))
		self.assertFalse(os.access(self.android / "build-tools" / "37.0.0" / "lib" / "d8.jar", os.X_OK))

	def fetch_test(self):
		with contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_android_test()

	def test_emulator_and_images_land_in_googles_layout(self):
		self.fetch_test()
		self.assertEqual((self.android / "emulator" / ("emulator" + self.EXE)).read_bytes(), b"emulator")
		self.assertEqual((self.android / "emulator" / "lib" / "hw.ini").read_bytes(), b"hw")
		atd = self.android / "system-images" / "android-33" / "aosp_atd" / "x86_64"
		self.assertEqual((atd / "system.img").read_bytes(), b"system 33")
		self.assertEqual((self.android / "system-images" / "android-36" / "google_apis_ps16k" / "x86_64" / "system.img").read_bytes(), b"system 36")
		self.assertEqual((self.android / "licenses" / "android-sdk-license").read_text(encoding="ascii").split(), ["1234abcd"])
		self.assertFalse((self.android / "ndk").exists())

	def test_test_flag_without_the_license_fetches_nothing(self):
		output = io.StringIO()
		with mock.patch("sys.argv", ["fetch_prebuilt.py", "--skip-dxc", "--android-test"]), contextlib.redirect_stdout(output):
			self.assertEqual(fetch_prebuilt.main(), 1)
		self.assertIn("Android SDK license was not accepted", output.getvalue())
		self.assertFalse(self.android.exists())

	def test_versions_without_a_test_entry_are_named(self):
		versions = json.loads(fetch_prebuilt.ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
		del versions["test"]
		fetch_prebuilt.ANDROID_VERSIONS_PATH.write_text(json.dumps(versions), encoding="utf-8")
		with self.assertRaisesRegex(RuntimeError, "AndroidVersions.json has no test entry. Run python Scripts/update_android_versions.py"):
			self.fetch_test()

	def test_image_archives_are_kept_under_their_kind(self):
		kept = self.root / "kept"
		kept.mkdir()
		fetch_prebuilt.ARCHIVES_DIR = kept
		self.fetch_test()
		self.assertTrue((kept / "aosp_atd-x86_64-33_r02.zip").is_file())
		self.assertTrue((kept / "google_apis-x86_64-36_r02.zip").is_file())
		self.assertTrue((kept / "emulator.zip").is_file())

	def test_host_abi_filters_multi_abi_system_images(self):
		versions = json.loads(fetch_prebuilt.ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
		folder = self.archives / "sys-img" / "aosp_atd"
		folder.mkdir(parents=True, exist_ok=True)
		arm_image = folder / "arm64-v8a-33_r02.zip"
		with zipfile.ZipFile(arm_image, "w") as zf:
			zf.writestr("arm64-v8a/system.img", "system 33 arm64")
		versions["test"]["systemImages"].append(dict({
			"path": "system-images;android-33;aosp_atd;arm64-v8a",
			"api": 33, "tag": "aosp_atd", "abi": "arm64-v8a", "pageSize": 4096, "revision": 2,
		}, **self.entry(arm_image)))
		fetch_prebuilt.ANDROID_VERSIONS_PATH.write_text(json.dumps(versions), encoding="utf-8")
		with mock.patch.object(fetch_prebuilt.platform, "machine", lambda: "arm64"):
			self.fetch_test()
		self.assertTrue((self.android / "system-images" / "android-33" / "aosp_atd" / "arm64-v8a" / "system.img").is_file())
		self.assertFalse((self.android / "system-images" / "android-33" / "aosp_atd" / "x86_64").exists())

	@unittest.skipUnless(fetch_prebuilt.HOST_IS_MACOS, "ld64.lld symlink applies on macOS hosts")
	def test_stage_ld64_lld_links_to_lld(self):
		bin_dir = self.root / "llvm-bin"
		bin_dir.mkdir()
		(bin_dir / "lld").write_bytes(b"lld")
		fetch_prebuilt.stage_ld64_lld(bin_dir)
		link = bin_dir / "ld64.lld"
		self.assertTrue(link.is_symlink())
		self.assertEqual(os.readlink(link), "lld")

	def test_gradle_lands_under_its_version_with_no_license(self):
		output = io.StringIO()
		with mock.patch("sys.argv", ["fetch_prebuilt.py", "--skip-dxc", "--android-gradle"]), contextlib.redirect_stdout(output):
			self.assertEqual(fetch_prebuilt.main(), 0)
		gradle = self.android / "gradle" / "9.9.1"
		self.assertEqual((gradle / "bin" / "gradle").read_bytes(), b"launcher")
		self.assertEqual((gradle / "lib" / "gradle-launcher-9.9.1.jar").read_bytes(), b"jar")
		self.assertTrue(fetch_prebuilt.is_current(gradle, "9.9.1"))
		self.assertFalse((self.android / "ndk").exists())
		self.assertFalse((self.android / "licenses").exists())

	def test_versions_without_gradle_are_named(self):
		versions = json.loads(fetch_prebuilt.ANDROID_VERSIONS_PATH.read_text(encoding="utf-8"))
		del versions["gradle"]
		fetch_prebuilt.ANDROID_VERSIONS_PATH.write_text(json.dumps(versions), encoding="utf-8")
		with self.assertRaisesRegex(RuntimeError, "AndroidVersions.json has no gradle entry"), contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_android_gradle()

	def test_symbolic_link_follows_the_host(self):
		self.ndk_entries.append((f"android-ndk-r30/{self.SYSROOT}/usr/lib/link.so", b"aarch64-linux-android/33/libc.so", self.LINK_MODE))
		self.write_versions()
		if fetch_prebuilt.HOST_IS_WINDOWS:
			with self.assertRaisesRegex(RuntimeError, "usr/lib/link.so' in ndk.zip is a symbolic link"):
				self.fetch()
		else:
			self.fetch()
			link = self.android / "ndk" / "30.0.100" / self.SYSROOT / "usr" / "lib" / "link.so"
			self.assertTrue(link.is_symlink())
			self.assertEqual(link.read_bytes(), b"stub")


EMCC_STAND_IN = b"""import os
import sys
if sys.argv[1:] == ["--check"]:
	folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cache")
	os.makedirs(folder, exist_ok=True)
	with open(os.path.join(folder, "sanity.txt"), "w") as out:
		out.write(os.environ["EM_CONFIG"] + "|" + os.environ["EMSDK_PYTHON"])
	print("emcc 7.0.1", file=sys.stderr)
"""


class WebToolsTest(unittest.TestCase):

	WINDOWS = fetch_prebuilt.HOST_IS_WINDOWS
	MACOS = fetch_prebuilt.HOST_IS_MACOS
	EXE = ".exe" if WINDOWS else ""
	HOST = fetch_prebuilt.HOST
	COMMIT = "e7dd86c48cc66556df5a09290e7f3d9e9ace9d8b"
	TAG = "v20261203.214319"
	EMSCRIPTEN_SUFFIX = ".zip" if WINDOWS else ("-arm64.tar.xz" if MACOS else ".tar.xz")
	NODE_TOP = "node-v24.19.0-win-x64" if WINDOWS else ("node-v24.19.0-darwin-arm64" if MACOS else "node-v24.19.0-linux-x64")
	NODE_SUFFIX = ".zip" if WINDOWS else (".tar.gz" if MACOS else ".tar.xz")
	NODE = "node.exe" if WINDOWS else "bin/node"
	DAWN_TOP = f"Dawn-{COMMIT}-{'windows-latest' if WINDOWS else ('macos-arm64' if MACOS else 'ubuntu-latest')}-Release"
	CHROME_TOP = "chrome-win64" if WINDOWS else ("chrome-mac-arm64" if MACOS else "chrome-linux64")
	CHROME_BIN = fetch_prebuilt.CHROME_BINARY
	TOOL = 0o755
	DATA = 0o644

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.prebuilt = self.root / "Prebuilt"
		self.web = self.prebuilt / "web"
		self.archives = self.root / "archives"
		self.archives.mkdir()
		self.saved = (fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.WEB_VERSIONS_PATH, fetch_prebuilt.ARCHIVES_DIR)
		fetch_prebuilt.PREBUILT_DIR = self.prebuilt
		fetch_prebuilt.WEB_VERSIONS_PATH = self.root / "WebVersions.json"
		fetch_prebuilt.ARCHIVES_DIR = None
		python = mock.patch.object(fetch_prebuilt, "emscripten_python", lambda versions: sys.executable)
		python.start()
		self.addCleanup(python.stop)
		tint_check = mock.patch.object(fetch_prebuilt, "check_tint", lambda path: None)
		tint_check.start()
		self.addCleanup(tint_check.stop)
		self.emscripten_entries = [
			(f"install/bin/clang{self.EXE}", b"compiler", self.TOOL),
			(f"install/bin/wasm32-clang{self.EXE}", b"compiler", self.TOOL),
			(f"install/bin/wasm-ld{self.EXE}", b"linker", self.TOOL),
			(f"install/bin/lld{self.EXE}", b"linker", self.TOOL),
			(f"install/bin/clangd{self.EXE}", b"language server", self.TOOL),
			("install/emscripten/emcc.py", EMCC_STAND_IN, self.DATA),
			("install/emscripten/cache/sysroot/lib/wasm32-emscripten/libc.a", b"library", self.DATA),
			("install/emscripten/test/hello_world.c", b"test", self.DATA),
			("install/emscripten/tools/test/kept.py", b"tool", self.DATA),
			("install/lib/clang/24/include/stddef.h", b"header", self.DATA),
			("install/share/doc.txt", b"doc", self.DATA),
		]
		self.write_versions()

	def tearDown(self):
		fetch_prebuilt.PREBUILT_DIR, fetch_prebuilt.WEB_VERSIONS_PATH, fetch_prebuilt.ARCHIVES_DIR = self.saved

	def make_archive(self, name, entries, links=()):
		path = self.archives / name
		if name.endswith(".zip"):
			with zipfile.ZipFile(path, "w") as zf:
				for entry, data, mode in entries:
					info = zipfile.ZipInfo(entry)
					info.external_attr = (0o100000 | mode) << 16
					zf.writestr(info, data)
			return path
		with tarfile.open(path, "w:" + name.rsplit(".", 1)[-1]) as tar:
			for entry, data, mode in entries:
				info = tarfile.TarInfo(entry)
				info.size = len(data)
				info.mode = mode
				tar.addfile(info, io.BytesIO(data))
			for entry, destination in links:
				info = tarfile.TarInfo(entry)
				info.type = tarfile.SYMTYPE
				info.linkname = destination
				tar.addfile(info)
		return path

	def entry(self, path, digest=None):
		return {"url": path.as_uri(), "size": path.stat().st_size, "sha256": digest or hashlib.sha256(path.read_bytes()).hexdigest()}

	def write_versions(self, emscripten_digest=None, emscripten_version="7.0.1", links=()):
		emscripten = self.make_archive("wasm-binaries" + self.EMSCRIPTEN_SUFFIX, self.emscripten_entries, links)
		node = self.make_archive(self.NODE_TOP + self.NODE_SUFFIX, [
			(f"{self.NODE_TOP}/{self.NODE}", b"node", self.TOOL),
			(f"{self.NODE_TOP}/LICENSE", b"node license", self.DATA),
			(f"{self.NODE_TOP}/README.md", b"readme", self.DATA),
			(f"{self.NODE_TOP}/node_modules/npm/package.json", b"npm", self.DATA),
		])
		python_win = self.make_archive("python-3.13.3-0-win-amd64.zip", [("python.exe", b"python", self.TOOL), ("Lib/os.py", b"library", self.DATA)])
		python_mac = self.make_archive("python-3.13.3-0-macos-arm64.tar.gz", [
			("python-3.13.3-0/bin/python3", b"python", self.TOOL),
			("python-3.13.3-0/lib/python3.13/os.py", b"library", self.DATA),
		])
		dawn = self.make_archive(self.DAWN_TOP + ".tar.gz", [
			(f"{self.DAWN_TOP}/bin/tint{self.EXE}", b"tint", self.TOOL),
			(f"{self.DAWN_TOP}/bin/tint_info{self.EXE}", b"info", self.TOOL),
			(f"{self.DAWN_TOP}/lib/dawn.lib", b"library", self.DATA),
			(f"{self.DAWN_TOP}/include/webgpu/webgpu.h", b"header", self.DATA),
		])
		bindings = self.make_archive(f"emdawnwebgpu_pkg-{self.TAG}.zip", [
			("emdawnwebgpu_pkg/emdawnwebgpu.port.py", b"port", self.DATA),
			("emdawnwebgpu_pkg/webgpu/include/webgpu/webgpu.h", b"header", self.DATA),
			("emdawnwebgpu_pkg/webgpu/src/LICENSE", b"bindings license", self.DATA),
		])
		license = self.archives / "LICENSE"
		license.write_bytes(b"dawn license")
		chrome = self.make_archive(self.CHROME_TOP + ".zip", [
			(f"{self.CHROME_TOP}/{self.CHROME_BIN}", b"browser", self.TOOL),
			(f"{self.CHROME_TOP}/locales/en-US.pak", b"locale", self.DATA),
		])
		versions = {
			"floor": {"read": "2026-11-28", "chrome": 137, "firefox": 153, "safari": 27},
			"emscripten": {"version": emscripten_version, "commit": "9146b21a", "hosts": {self.HOST: self.entry(emscripten, emscripten_digest)}},
			"node": {"version": "24.19.0", "hosts": {self.HOST: self.entry(node)}},
			"python": {"version": "3.13.3", "hosts": {"macos": self.entry(python_mac), "windows": self.entry(python_win)}},
			"dawn": {"tag": self.TAG, "commit": self.COMMIT, "hosts": {self.HOST: self.entry(dawn)}, "bindings": self.entry(bindings),
					 "license": self.entry(license)},
			"test": {"chrome": {"version": "158.0.8127.107", "hosts": {self.HOST: self.entry(chrome)}}},
		}
		fetch_prebuilt.WEB_VERSIONS_PATH.write_text(json.dumps(versions), encoding="utf-8")

	def fetch(self):
		with contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_web()

	def fetch_test(self):
		with contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_web_test()

	def test_tools_land_under_their_versions(self):
		self.fetch()
		emscripten = self.web / "emscripten" / "7.0.1"
		self.assertEqual((emscripten / "bin" / ("clang" + self.EXE)).read_bytes(), b"compiler")
		self.assertEqual((emscripten / "emscripten" / "emcc.py").read_bytes(), EMCC_STAND_IN)
		self.assertEqual((emscripten / "emscripten" / "cache" / "sysroot" / "lib" / "wasm32-emscripten" / "libc.a").read_bytes(), b"library")
		self.assertEqual((emscripten / "lib" / "clang" / "24" / "include" / "stddef.h").read_bytes(), b"header")
		self.assertEqual((self.web / "node" / "24.19.0" / self.NODE).read_bytes(), b"node")
		self.assertEqual((self.web / "tint" / self.TAG / "bin" / ("tint" + self.EXE)).read_bytes(), b"tint")
		self.assertEqual((self.web / "emdawnwebgpu" / self.TAG / "emdawnwebgpu.port.py").read_bytes(), b"port")
		self.assertEqual((self.web / "emdawnwebgpu" / self.TAG / "webgpu" / "include" / "webgpu" / "webgpu.h").read_bytes(), b"header")
		self.assertTrue(fetch_prebuilt.is_current(emscripten, "7.0.1"))
		self.assertFalse((self.web / "chrome").exists())

	def test_emscriptens_tests_and_compiler_copies_are_left_out(self):
		self.fetch()
		emscripten = self.web / "emscripten" / "7.0.1"
		self.assertFalse((emscripten / "emscripten" / "test").exists())
		self.assertTrue((emscripten / "emscripten" / "tools" / "test" / "kept.py").is_file())
		self.assertTrue((emscripten / "bin" / ("wasm-ld" + self.EXE)).is_file())
		self.assertFalse((emscripten / "bin" / ("clangd" + self.EXE)).exists())
		for name in ("wasm32-clang", "lld"):
			self.assertEqual((emscripten / "bin" / (name + self.EXE)).exists(), not self.WINDOWS, name)
		self.assertFalse((emscripten / "share").exists())
		self.assertFalse((emscripten / "install").exists())

	def test_node_is_its_program_and_license(self):
		self.fetch()
		node = self.web / "node" / "24.19.0"
		self.assertEqual((node / "LICENSE").read_bytes(), b"node license")
		self.assertFalse((node / "README.md").exists())
		self.assertFalse((node / "node_modules").exists())

	def test_tint_is_the_only_file_of_dawns_archive(self):
		self.fetch()
		tint = self.web / "tint" / self.TAG
		self.assertEqual((tint / "LICENSE").read_bytes(), b"dawn license")
		self.assertFalse((tint / "lib").exists())
		self.assertFalse((tint / "include").exists())
		self.assertFalse((tint / "bin" / ("tint_info" + self.EXE)).exists())

	def test_python_is_fetched_on_windows_and_macos_hosts(self):
		self.fetch()
		python = self.web / "python" / "3.13.3"
		if self.WINDOWS:
			self.assertEqual((python / "python.exe").read_bytes(), b"python")
			self.assertEqual((python / "Lib" / "os.py").read_bytes(), b"library")
		elif self.MACOS:
			self.assertEqual((python / "bin" / "python3").read_bytes(), b"python")
			self.assertEqual((python / "lib" / "python3.13" / "os.py").read_bytes(), b"library")
		else:
			self.assertFalse((self.web / "python").exists())

	def test_emscripten_config_has_relative_paths_and_no_cache(self):
		self.fetch()
		root = self.web / "emscripten" / "7.0.1"
		folder = root / "emscripten"
		config = {}
		with mock.patch.dict(os.environ, {"EMSDK_PYTHON": "elsewhere"}):
			exec((folder / ".emscripten").read_text(encoding="utf-8"), config)
			self.assertEqual(os.environ["EMSDK_PYTHON"], sys.executable)
		self.assertEqual(sorted(key for key in config if key.isupper()), ["BINARYEN_ROOT", "LLVM_ROOT", "NODE_JS"])
		for key in ("BINARYEN_ROOT", "LLVM_ROOT", "NODE_JS"):
			self.assertTrue(config[key].startswith("$CFGDIR"), key)
		self.assertTrue((Path(config["LLVM_ROOT"].replace("$CFGDIR", str(folder))) / ("clang" + self.EXE)).is_file())
		self.assertTrue((Path(config["BINARYEN_ROOT"].replace("$CFGDIR", str(folder))) / "bin").is_dir())
		self.assertEqual(Path(config["NODE_JS"].replace("$CFGDIR", str(folder))).read_bytes(), b"node")
		self.assertEqual(fetch_prebuilt.emscripten_config(root), folder / ".emscripten")
		self.assertNotIn(b"\r", (folder / ".emscripten").read_bytes())

	def test_kept_bytes_are_what_the_fetch_extracts(self):
		self.fetch()
		versions = json.loads(fetch_prebuilt.WEB_VERSIONS_PATH.read_text(encoding="utf-8"))
		for component in fetch_prebuilt.web_components(versions, self.HOST):
			written = {".fetched"} | ({"LICENSE"} if component.folder == "tint" else set()) | (
				{".emscripten", "sanity.txt"} if component.folder == "emscripten" else set())
			folder = self.web / component.folder / component.version
			extracted = sum(path.stat().st_size for path in folder.rglob("*") if path.is_file() and path.name not in written)
			archive = self.archives / fetch_prebuilt.archive_name(component.entry["url"])
			self.assertEqual(fetch_prebuilt.kept_bytes(archive, component.top, component.kept), extracted, component.what)

	def test_check_registers_the_config_with_emscriptens_cache(self):
		self.fetch()
		root = self.web / "emscripten" / "7.0.1" / "emscripten"
		self.assertEqual((root / "cache" / "sanity.txt").read_text(encoding="utf-8"), f"{root / '.emscripten'}|{sys.executable}")

	def test_stale_sanity_file_is_replaced_and_libraries_stay(self):
		self.fetch()
		cache = self.web / "emscripten" / "7.0.1" / "emscripten" / "cache"
		(cache / "sanity.txt").write_text("7.0.1|another root", encoding="utf-8")
		self.fetch()
		self.assertNotIn("another root", (cache / "sanity.txt").read_text(encoding="utf-8"))
		self.assertEqual((cache / "sysroot" / "lib" / "wasm32-emscripten" / "libc.a").read_bytes(), b"library")

	def test_failed_check_is_named(self):
		self.emscripten_entries = [entry for entry in self.emscripten_entries if not entry[0].endswith("emcc.py")]
		self.emscripten_entries.append(("install/emscripten/emcc.py", b"import sys\nprint('no clang')\nsys.exit(3)\n", self.DATA))
		self.write_versions()
		with self.assertRaisesRegex(RuntimeError, "Emscripten at .* failed its check \\(exit 3\\):\nno clang"):
			self.fetch()

	def test_wrong_hash_extracts_nothing(self):
		self.write_versions(emscripten_digest=hashlib.sha256(b"another archive").hexdigest())
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
			self.fetch()
		self.assertFalse((self.web / "emscripten").exists())
		self.assertFalse((self.web / "node").exists())

	def test_second_run_downloads_nothing(self):
		self.fetch()
		self.fetch_test()
		shutil.rmtree(self.archives)
		self.fetch()
		self.fetch_test()
		self.assertTrue((self.web / "emscripten" / "7.0.1" / "emscripten" / "emcc.py").is_file())

	def test_new_version_replaces_the_older_one(self):
		self.fetch()
		self.write_versions(emscripten_version="7.0.2")
		self.fetch()
		self.assertEqual(sorted(path.name for path in (self.web / "emscripten").iterdir()), ["7.0.2"])
		self.assertTrue((self.web / "emscripten" / "7.0.2" / "emscripten" / ".emscripten").is_file())

	def test_older_version_is_left_when_the_new_hash_is_wrong(self):
		self.fetch()
		self.write_versions(emscripten_digest=hashlib.sha256(b"another archive").hexdigest(), emscripten_version="7.0.2")
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
			self.fetch()
		self.assertTrue((self.web / "emscripten" / "7.0.1" / "emscripten" / "emcc.py").is_file())
		self.assertFalse(fetch_prebuilt.is_current(self.web / "emscripten" / "7.0.2", "7.0.2"))

	def test_archive_layout_change_is_named(self):
		self.emscripten_entries = [entry for entry in self.emscripten_entries if not entry[0].endswith("emcc.py")]
		self.write_versions()
		with self.assertRaisesRegex(RuntimeError, "emscripten/emcc.py not found in the Emscripten archive"):
			self.fetch()

	def test_archives_are_kept_under_names_with_a_version(self):
		kept = self.root / "kept"
		kept.mkdir()
		fetch_prebuilt.ARCHIVES_DIR = kept
		self.fetch()
		self.fetch_test()
		self.assertTrue((kept / ("7.0.1-wasm-binaries" + self.EMSCRIPTEN_SUFFIX)).is_file())
		self.assertTrue((kept / (self.NODE_TOP + self.NODE_SUFFIX)).is_file())
		self.assertTrue((kept / (self.DAWN_TOP + ".tar.gz")).is_file())
		self.assertTrue((kept / f"dawn-{self.COMMIT}-LICENSE").is_file())
		self.assertTrue((kept / f"158.0.8127.107-{self.CHROME_TOP}.zip").is_file())

	def test_chrome_lands_under_its_version_without_the_tools(self):
		self.fetch_test()
		chrome = self.web / "chrome" / "158.0.8127.107"
		self.assertEqual((chrome / self.CHROME_BIN).read_bytes(), b"browser")
		self.assertEqual((chrome / "locales" / "en-US.pak").read_bytes(), b"locale")
		self.assertFalse((self.web / "emscripten").exists())

	@unittest.skipUnless(fetch_prebuilt.HOST_IS_WINDOWS, "app package access exists on Windows only")
	def test_chrome_folder_is_readable_by_app_packages_before_extraction(self):
		calls = []
		run = fetch_prebuilt.subprocess.run

		def record(command, **options):
			calls.append((command, any((self.web / "chrome").rglob("chrome.exe"))))
			return run(command, **options)

		with mock.patch.object(fetch_prebuilt.subprocess, "run", record):
			self.fetch_test()
		chrome = self.web / "chrome" / "158.0.8127.107"
		self.assertEqual(calls, [(["icacls", str(chrome), "/grant", "*S-1-15-2-1:(OI)(CI)(RX)", "*S-1-15-2-2:(OI)(CI)(RX)"], False)])
		listing = fetch_prebuilt.subprocess.run(["icacls", str(chrome / "chrome.exe")], capture_output=True, text=True).stdout
		self.assertIn("APPLICATION PACKAGE AUTHORITY", listing)

	def test_flags_reach_both_fetches(self):
		with mock.patch("sys.argv", ["fetch_prebuilt.py", "--skip-dxc", "--web", "--web-test"]), \
				mock.patch.object(fetch_prebuilt, "fetch_dotnet_wasm_packs") as wasm_packs, \
				contextlib.redirect_stdout(io.StringIO()):
			self.assertEqual(fetch_prebuilt.main(), 0)
		wasm_packs.assert_called_once()
		self.assertTrue((self.web / "emscripten" / "7.0.1" / "emscripten" / ".emscripten").is_file())
		self.assertTrue((self.web / "chrome" / "158.0.8127.107" / self.CHROME_BIN).is_file())

	@unittest.skipIf(fetch_prebuilt.HOST_IS_WINDOWS, "Windows has no executable bit")
	def test_tools_keep_the_archives_modes(self):
		self.fetch()
		self.fetch_test()
		self.assertTrue(os.access(self.web / "emscripten" / "7.0.1" / "bin" / "clang", os.X_OK))
		self.assertTrue(os.access(self.web / "node" / "24.19.0" / "bin" / "node", os.X_OK))
		self.assertTrue(os.access(self.web / "tint" / self.TAG / "bin" / "tint", os.X_OK))
		self.assertTrue(os.access(self.web / "chrome" / "158.0.8127.107" / self.CHROME_BIN, os.X_OK))
		self.assertFalse(os.access(self.web / "emscripten" / "7.0.1" / "emscripten" / "emcc.py", os.X_OK))

	@unittest.skipIf(fetch_prebuilt.HOST_IS_WINDOWS, "the Windows archive has no links")
	def test_links_to_the_compiler_and_linker_are_kept(self):
		self.write_versions(links=[("install/bin/clang++", "clang"), ("install/bin/wasm-ld2", "lld")])
		self.fetch()
		binaries = self.web / "emscripten" / "7.0.1" / "bin"
		self.assertTrue((binaries / "clang++").is_symlink())
		self.assertEqual((binaries / "clang++").read_bytes(), b"compiler")
		self.assertEqual((binaries / "wasm-ld2").read_bytes(), b"linker")


class DebianSourcesFetchTest(unittest.TestCase):

	def test_fetches_all_pinned_sources_and_skips_verified_files(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		expected = fetch_prebuilt.linux_pack.GLIBC_SOURCE_FILES + fetch_prebuilt.linux_pack.GCC_SOURCE_FILES
		self.assertEqual(len(expected), 6)

		first_name = Path(expected[0][0]).name
		downloaded = []

		def fake_download(url, sha256, out):
			downloaded.append((url, sha256, out.name))
			out.write_bytes(b"source-payload")

		(root / first_name).write_bytes(b"already-present")
		real_digest = fetch_prebuilt.file_digest

		def fake_digest(path, algorithm="sha256"):
			return expected[0][1] if path.name == first_name else real_digest(path, algorithm)

		with mock.patch.object(fetch_prebuilt, "download_verified", fake_download), \
				mock.patch.object(fetch_prebuilt, "file_digest", fake_digest), \
				contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_debian_sources(root)

		self.assertEqual([name for _, _, name in downloaded], [Path(u).name for u, _ in expected[1:]])


class DotNetWasmPacksFetchTest(unittest.TestCase):

	def test_skips_signed_nuget_org_illink_tasks(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		pin_path = root / "DotNetPin.json"
		llvm_ver = "10.0.0-rc.1.26357.1"
		host_rid = fetch_prebuilt.DOTNET_HOST_RID

		buf = io.BytesIO()
		with zipfile.ZipFile(buf, "w") as zf:
			zf.writestr("tools/ilc", b"ilc")
		nupkg_bytes = buf.getvalue()
		digest = hashlib.sha512(nupkg_bytes).hexdigest()

		pin = {
			"runtimeVersion": "10.0.15",
			"wasmLlvmVersion": llvm_ver,
			"wasmLlvmFeed": "https://example.invalid/feed/v3-flatcontainer",
			"packs": {
				f"microsoft.dotnet.ilcompiler.llvm/{llvm_ver}": digest,
				f"runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm/{llvm_ver}": digest,
				f"runtime.browser-wasm.microsoft.dotnet.ilcompiler.llvm/{llvm_ver}": digest,
				"microsoft.net.illink.tasks/10.0.15": digest,
			},
		}
		pin_path.write_text(json.dumps(pin), encoding="utf-8")

		downloaded = []

		def fake_download(url, expected_hash, dest, algorithm="sha256"):
			downloaded.append((url, algorithm))
			dest.write_bytes(nupkg_bytes)

		with mock.patch.object(fetch_prebuilt, "DOTNET_PIN_PATH", pin_path), \
				mock.patch.object(fetch_prebuilt, "PREBUILT_DIR", root), \
				mock.patch.object(fetch_prebuilt, "download_verified", fake_download), \
				contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_dotnet_wasm_packs()

		self.assertEqual(len(downloaded), 3)
		self.assertTrue(all("ilcompiler.llvm" in url for url, _ in downloaded))
		self.assertFalse((root / "nuget" / "microsoft.net.illink.tasks").exists())

	def test_uses_pack_urls_override_and_chmods_tools_dylibs(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		pin_path = root / "DotNetPin.json"
		llvm_ver = "10.0.0-rc.1.26357.1"
		host_rid = fetch_prebuilt.DOTNET_HOST_RID
		host_pkg = f"runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm/{llvm_ver}"
		custom_url = f"https://releases.invalid/prebuilt-macos-web-1/runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm.{llvm_ver}.nupkg"

		buf = io.BytesIO()
		with zipfile.ZipFile(buf, "w") as zf:
			zf.writestr("tools/ilc", b"ilc")
			zf.writestr("tools/libclrjit_universal_llvm32_arm64.dylib", b"jit")
		nupkg_bytes = buf.getvalue()
		digest = hashlib.sha512(nupkg_bytes).hexdigest()

		pin = {
			"runtimeVersion": "10.0.15",
			"wasmLlvmVersion": llvm_ver,
			"wasmLlvmFeed": "https://example.invalid/feed/v3-flatcontainer",
			"packUrls": {host_pkg: custom_url},
			"packs": {
				f"microsoft.dotnet.ilcompiler.llvm/{llvm_ver}": digest,
				host_pkg: digest,
				f"runtime.browser-wasm.microsoft.dotnet.ilcompiler.llvm/{llvm_ver}": digest,
			},
		}
		pin_path.write_text(json.dumps(pin), encoding="utf-8")

		downloaded = []

		def fake_download(url, expected_hash, dest, algorithm="sha256"):
			downloaded.append((url, algorithm))
			dest.write_bytes(nupkg_bytes)

		with mock.patch.object(fetch_prebuilt, "DOTNET_PIN_PATH", pin_path), \
				mock.patch.object(fetch_prebuilt, "PREBUILT_DIR", root), \
				mock.patch.object(fetch_prebuilt, "download_verified", fake_download), \
				contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_dotnet_wasm_packs()

		urls = [url for url, _ in downloaded]
		self.assertIn(custom_url, urls)
		self.assertEqual(len(urls), 3)
		if not fetch_prebuilt.HOST_IS_WINDOWS:
			tools_dir = root / "nuget" / f"runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm" / llvm_ver / "tools"
			self.assertEqual((tools_dir / "ilc").stat().st_mode & 0o777, 0o755)
			self.assertEqual((tools_dir / "libclrjit_universal_llvm32_arm64.dylib").stat().st_mode & 0o777, 0o755)

	def test_fetch_dotnet_packs_fetches_host_custom_and_skips_foreign_custom(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		pin_path = root / "DotNetPin.json"
		host_rid = fetch_prebuilt.DOTNET_HOST_RID
		foreign_rid = "win-x64" if host_rid != "win-x64" else "osx-arm64"
		host_pkg = f"runtime.{host_rid}.microsoft.dotnet.ilcompiler.llvm/10.0.0-rc.1.26357.1"
		foreign_pkg = f"runtime.{foreign_rid}.microsoft.dotnet.ilcompiler.llvm/10.0.0-rc.1.26357.1"
		nuget_pkg = "microsoft.dotnet.ilcompiler/10.0.15"

		buf = io.BytesIO()
		with zipfile.ZipFile(buf, "w") as zf:
			zf.writestr("tools/ilc", b"ilc")
		nupkg_bytes = buf.getvalue()
		digest = hashlib.sha512(nupkg_bytes).hexdigest()

		nuget_dest = root / "nuget" / "microsoft.dotnet.ilcompiler" / "10.0.15"
		nuget_dest.mkdir(parents=True)
		(nuget_dest / "microsoft.dotnet.ilcompiler.10.0.15.nupkg").write_bytes(nupkg_bytes)

		pin = {
			"sdkVersion": "10.0.404",
			"runtimeVersion": "10.0.15",
			"packUrls": {
				host_pkg: "https://releases.invalid/host.nupkg",
				foreign_pkg: "https://releases.invalid/foreign.nupkg",
			},
			"packs": {nuget_pkg: digest, host_pkg: digest, foreign_pkg: digest},
		}
		pin_path.write_text(json.dumps(pin), encoding="utf-8")

		downloaded = []

		def fake_download(url, expected_hash, dest, algorithm="sha256"):
			downloaded.append(url)
			dest.write_bytes(nupkg_bytes)

		with mock.patch.object(fetch_prebuilt, "DOTNET_PIN_PATH", pin_path), \
				mock.patch.object(fetch_prebuilt, "PREBUILT_DIR", root), \
				mock.patch.object(fetch_prebuilt, "download_verified", fake_download), \
				contextlib.redirect_stdout(io.StringIO()):
			fetch_prebuilt.fetch_dotnet_packs()

		self.assertEqual(downloaded, ["https://releases.invalid/host.nupkg"])


class TintCheckTest(unittest.TestCase):

	def test_accepts_spirv_capable_tint_and_rejects_wgsl_only(self):
		ok = mock.Mock(returncode=1, stdout="--input-format <wgsl|spirv|spvasm>\n", stderr="")
		with mock.patch.object(fetch_prebuilt.subprocess, "run", return_value=ok):
			fetch_prebuilt.check_tint(Path("tint"))
		bad = mock.Mock(returncode=1, stdout="--format <none|wgsl>\n  .spv -> spirv\n--input-format <wgsl>\n", stderr="")
		with mock.patch.object(fetch_prebuilt.subprocess, "run", return_value=bad):
			with self.assertRaisesRegex(RuntimeError, "TINT_BUILD_SPV_READER=ON"):
				fetch_prebuilt.check_tint(Path("tint"))


if __name__ == "__main__":
	unittest.main()
