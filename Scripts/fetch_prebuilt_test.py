import contextlib
import hashlib
import io
import json
import shutil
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
RID = "win-x64" if fetch_prebuilt.HOST_IS_WINDOWS else "linux-x64"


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
	HOST = fetch_prebuilt.ANDROID_HOST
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
		payload = self.root / "payload" / "jdk-21.0.9+10" / "bin"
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


if __name__ == "__main__":
	unittest.main()
